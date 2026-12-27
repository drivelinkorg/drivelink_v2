#include "file_picker.hpp"
#include "app_settings.hpp"

#include <QCollator>
#include <QDir>
#include <QPromise>
#include <QRegularExpression>
#include <QThread>
#include <algorithm>
#include <limits>
#include <utility>

using namespace Qt::StringLiterals;

namespace drivelink::gui {
namespace {

QVariantMap placeData(const QString &label, const QString &path)
{
    return {{u"label"_s, label}, {u"path"_s, path}};
}

template <typename Result, typename Work>
void launch(QPromise<Result> promise, Work work)
{
    // OS filesystem calls are not necessarily cancellable. Only copied data
    // and a Qt future cross the thread boundary; neither closing the picker
    // nor destroying its watchers waits for a blocked call. Keep Qt filesystem
    // calls on QThread; Qt's adopted threads can fault on MinGW teardown.
    auto *thread = QThread::create([promise = std::move(promise), work = std::move(work)]() mutable {
        if (!promise.isCanceled()) {
            work(promise);
        }
        promise.finish();
    });
    QObject::connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

} // namespace

FilePicker::FilePicker(QObject *parent) : QAbstractListModel(parent)
{
    connect(&m_volumeScan, &QFutureWatcherBase::resultReadyAt, this, [this](int index) {
        auto &places = index == 0 ? m_standard : m_volumes;
        places = m_volumeScan.resultAt(index);
        emit placesChanged();
    });
}

FilePicker::~FilePicker()
{
    discardWork();
    m_volumeScan.cancel();
}

QObject *FilePicker::settings() const
{
    return m_settings.data();
}

void FilePicker::setSettings(QObject *settings)
{
    m_settings = qobject_cast<AppSettings *>(settings);
}

int FilePicker::begin(const FilePickerOptions &options, QObject *owner, QQuickItem *launcher)
{
    if (active() || !owner || options.mode < OpenFile || options.mode > SelectDirectory) {
        return 0;
    }
    static const QRegularExpression stableKey(uR"(^[a-zA-Z0-9._-]*$)"_s);
    if (!stableKey.match(options.settingsKey).hasMatch()) {
        return 0;
    }
    if (m_nextId == std::numeric_limits<int>::max()) {
        m_nextId = 0;
    }
    m_requestId = ++m_nextId;
    const int id = m_requestId;
    m_ownerDestroyed = connect(owner, &QObject::destroyed, this, [this] {
        m_launcher.clear();
        cancel();
    });
    m_launcher = launcher;
    m_options = options;
    m_folder.clear();
    m_retryFolder.clear();
    m_history.clear();
    m_historyIndex = -1;
    m_filter = 0;
    m_search.clear();
    m_showHidden = false;
    m_sort = ByName;
    m_descending = false;
    rebuildRows(QList<picker::Entry>{});

    const QString initial = picker::localPath(options.initialFolder);
    const QString remembered = m_settings ? picker::localPath(m_settings->pickerFolder(options.settingsKey)) : QString{};
    m_name = mode() == SelectDirectory ? QString{} : options.suggestedName;
    discoverVolumes();
    run([initial, remembered, suggested = m_name](const picker::Stopped &stopped) {
        picker::Listing result;
        QStringList fallbacks{initial, remembered};
        fallbacks.removeAll(QString{});
        fallbacks.removeDuplicates();
        for (const auto &path : fallbacks) {
            if (stopped()) {
                break;
            }
            result = picker::listFolder(path, stopped);
            if (result.error.isEmpty()) {
                break;
            }
        }
        if (!stopped() && (result.folder.isEmpty() || !result.error.isEmpty())) {
            const auto places = picker::standardPlaces();
            for (const auto &path : {places.at(1).path, places.at(0).path}) {
                if (stopped() || path.isEmpty() || fallbacks.contains(path)) {
                    continue;
                }
                result = picker::listFolder(path, stopped);
                if (result.error.isEmpty()) {
                    break;
                }
            }
        }
        if (result.folder.isEmpty()) {
            result.error = tr("No starting folder is available. Choose a place or enter an absolute path.");
        }
        return [result = std::move(result), suggested](FilePicker &picker) {
            picker.showFolder(result, -1, suggested);
        };
    }, Loading, initial.isEmpty() ? remembered : initial);
    emit activeChanged();
    return id;
}

void FilePicker::finish(const QString &path, const QVariant &target)
{
    if (!active()) {
        return;
    }
    const auto url = path.isEmpty() ? QUrl{} : QUrl::fromLocalFile(path);
    if (!path.isEmpty() && (!url.isValid() || picker::localPath(url).isEmpty())) {
        setProblem(tr("This path could not be represented as a local file URL."));
        return;
    }
    if (!url.isEmpty() && m_settings && !m_options.settingsKey.isEmpty()) {
        const QString acceptedFolder = mode() == SelectDirectory ? path : picker::parentPath(path);
        m_settings->rememberPickerFolder(m_options.settingsKey, QUrl::fromLocalFile(acceptedFolder));
    }
    disconnect(m_ownerDestroyed);
    const int id = std::exchange(m_requestId, 0);
    const QPointer<QQuickItem> launcher = std::exchange(m_launcher, {});
    discardWork();
    m_overwrite.reset();
    m_problem.clear();
    m_state = Idle;
    emit stateChanged();
    m_acceptedTarget = target;
    emit activeChanged();
    emit finished(id, url, launcher);
    m_acceptedTarget.clear();
}

void FilePicker::cancel()
{
    finish({});
}

void FilePicker::escape()
{
    if (m_overwrite) {
        discardWork();
        m_overwrite.reset();
        setProblem({});
    } else {
        cancel();
    }
}

void FilePicker::discardWork()
{
    ++m_generation;
    m_pending = {};
    for (auto *watcher : m_running) {
        watcher->cancel();
    }
}

void FilePicker::run(Work work, State state, const QString &path, bool keepOverwrite)
{
    discardWork();
    m_state = state;
    m_problem.clear();
    if (!keepOverwrite) {
        m_overwrite.reset();
    }
    m_pending = [work = std::move(work), before = m_beforeIo, path](const picker::Stopped &stopped) {
        if (before) {
            before(path);
        }
        return stopped() ? Delivery{} : work(stopped);
    };
    emit stateChanged();
    startPending();
}

void FilePicker::startPending()
{
    // Reserve room to leave a stalled path. At capacity retain only the
    // latest operation; cancel never waits, and obsolete jobs cannot publish.
    if (!active() || !m_pending || m_running.size() >= 2) {
        return;
    }
    auto *watcher = new Watcher(this);
    m_running.append(watcher);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, generation = m_generation] {
        m_running.removeOne(watcher);
        watcher->deleteLater();
        if (active() && generation == m_generation && watcher->future().isResultReadyAt(0)) {
            m_state = Idle;
            const auto deliver = watcher->result();
            deliver(*this);
        }
        startPending();
    });
    QPromise<Delivery> promise;
    promise.start();
    watcher->setFuture(promise.future());
    launch(std::move(promise), [work = std::exchange(m_pending, {})](QPromise<Delivery> &job) {
        job.addResult(work([&] { return job.isCanceled(); }));
    });
}

void FilePicker::discoverVolumes()
{
    if (m_volumeScan.isRunning()) {
        return;
    }
    QPromise<QList<picker::Place>> promise;
    promise.start();
    m_volumeScan.setFuture(promise.future());
    launch(std::move(promise), [](QPromise<QList<picker::Place>> &job) {
        job.addResult(picker::standardPlaces());
        if (!job.isCanceled()) {
            job.addResult(picker::mountedPlaces());
        }
    });
}

QVariantList FilePicker::breadcrumbs() const
{
    QVariantList result;
    for (QString path = m_folder; !path.isEmpty(); path = picker::parentPath(path)) {
        const QString parent = picker::parentPath(path);
        result.prepend(placeData(parent.isEmpty() ? picker::displayPath(path) : picker::leafName(path), path));
    }
    return result;
}

QVariantList FilePicker::places() const
{
    QVariantList result;
    for (const auto &places : {&m_standard, &m_volumes}) {
        for (const auto &place : *places) {
            if (!place.path.isEmpty()) {
                result.append(placeData(place.label, place.path));
            }
        }
    }
    return result;
}

void FilePicker::showFolder(picker::Listing listing, int historyIndex, const QString &candidate)
{
    if (!listing.error.isEmpty()) {
        m_retryFolder = listing.folder;
        // Keep the last usable directory on a failed trip, but don't use an
        // old snapshot when the directory that failed is the current one.
        if (listing.folder == m_folder) {
            rebuildRows(QList<picker::Entry>{});
        }
        setProblem(listing.error);
        return;
    }
    m_retryFolder.clear();
    const bool changed = listing.folder != m_folder;
    m_folder = std::move(listing.folder);
    if (historyIndex >= 0) {
        m_historyIndex = historyIndex;
    } else if (changed) {
        m_history.resize(m_historyIndex + 1);
        m_history.append(m_folder);
        m_historyIndex = static_cast<int>(m_history.size()) - 1;
    }
    if (!candidate.isNull()) {
        m_name = candidate;
    } else if (changed && mode() != SaveFile) {
        m_name.clear();
    }
    rebuildRows(std::move(listing.rows));
    setProblem({});
}

void FilePicker::go(const QString &path, int historyIndex)
{
    if (!active() || path.isEmpty()) {
        return;
    }
    run([path, historyIndex](const picker::Stopped &stopped) {
        auto listing = picker::listFolder(path, stopped);
        return [listing = std::move(listing), historyIndex](FilePicker &picker) {
            picker.showFolder(listing, historyIndex, {});
        };
    }, Loading, path);
}

void FilePicker::navigate(const QString &directory)
{
    go(picker::enteredPath(m_folder, directory));
}

void FilePicker::back()
{
    if (canGoBack()) {
        go(m_history.at(m_historyIndex - 1), m_historyIndex - 1);
    }
}

void FilePicker::forward()
{
    if (canGoForward()) {
        go(m_history.at(m_historyIndex + 1), m_historyIndex + 1);
    }
}

void FilePicker::up()
{
    go(picker::parentPath(m_folder));
}

void FilePicker::refresh()
{
    discoverVolumes();
    go(m_retryFolder.isEmpty() ? m_folder : m_retryFolder);
}

void FilePicker::setProblem(const QString &problem)
{
    m_state = Idle;
    m_problem = problem;
    emit stateChanged();
}

void FilePicker::enterPath(const QString &text)
{
    if (active()) {
        choosePath(picker::enteredPath(m_folder, text), false);
    }
}

void FilePicker::pathEdited()
{
    if (active() && (m_state != Idle || m_overwrite)) {
        discardWork();
        m_overwrite.reset();
        setProblem({});
    }
}

void FilePicker::dropUrls(const QList<QUrl> &urls)
{
    if (!active()) {
        return;
    }
    if (urls.size() != 1) {
        discardWork();
        m_overwrite.reset();
        setProblem(tr("Drop one local file or folder."));
        return;
    }
    choosePath(picker::localPath(urls.first()), true);
}

void FilePicker::choosePath(const QString &path, bool fromDrop)
{
    if (path.isEmpty()) {
        discardWork();
        m_overwrite.reset();
        setProblem(tr("Enter an absolute or relative local path, or a local file URL."));
        return;
    }
    run([path, selectedMode = mode(), fromDrop](const picker::Stopped &stopped) -> Delivery {
        const auto kind = picker::pathKind(path);
        if (kind == picker::Kind::Directory) {
            auto listing = picker::listFolder(path, stopped);
            return [listing = std::move(listing)](FilePicker &picker) {
                picker.showFolder(listing, -1, {});
            };
        }
        if (selectedMode != SelectDirectory &&
            (kind == picker::Kind::File || (kind == picker::Kind::Missing && selectedMode == SaveFile && !fromDrop))) {
            const QString candidate = picker::leafName(path);
            auto listing = picker::listFolder(picker::parentPath(path), stopped);
            return [listing = std::move(listing), candidate](FilePicker &picker) {
                picker.showFolder(listing, -1, candidate);
            };
        }
        return [selectedMode](FilePicker &picker) {
            picker.setProblem(selectedMode == SelectDirectory ? tr("Choose an existing folder.")
                                                              : tr("Choose an existing file or folder."));
        };
    }, Loading, path);
}

void FilePicker::chooseRow(int row, bool activate)
{
    if (!active() || loading() || row < 0 || row >= m_rows.size()) {
        return;
    }
    const auto &entry = m_entries.at(m_rows.at(row));
    if (entry.kind == picker::Kind::Directory) {
        if (activate) {
            go(picker::childPath(m_folder, entry.name));
        } else if (mode() == SelectDirectory) {
            setName(entry.name);
        } else if (mode() == OpenFile) {
            setName({});
        }
    } else if (entry.kind == picker::Kind::File && mode() != SelectDirectory) {
        setName(entry.name);
    } else {
        discardWork();
        m_overwrite.reset();
        setProblem(tr("This entry is not a usable file or folder."));
    }
}

void FilePicker::setName(const QString &name)
{
    if (name == m_name || !active() || loading()) {
        return;
    }
    discardWork();
    m_overwrite.reset();
    m_name = name;
    setProblem({});
}

void FilePicker::createDirectory(const QString &leaf)
{
    if (!active() || m_folder.isEmpty() || m_state != Idle || m_overwrite) {
        return;
    }
    const QString path = picker::childPath(m_folder, leaf);
    run([folder = m_folder, leaf, path](const picker::Stopped &stopped) -> Delivery {
        const auto error = picker::createFolder(folder, leaf);
        if (!error.isEmpty()) {
            return [error](FilePicker &picker) { picker.setProblem(error); };
        }
        auto listing = picker::listFolder(path, stopped);
        return [listing = std::move(listing)](FilePicker &picker) { picker.showFolder(listing, -1, {}); };
    }, Loading, path);
}

QString FilePicker::overwritePath() const
{
    return m_overwrite ? picker::displayPath(m_overwrite->path) : QString{};
}

bool FilePicker::canAccept() const
{
    return active() && m_state == Idle && !m_folder.isEmpty() && !m_overwrite &&
           (mode() == SelectDirectory || !m_name.isEmpty());
}

void FilePicker::accept()
{
    if (!canAccept()) {
        return;
    }
    if (!m_name.isEmpty() && !picker::validLeaf(m_name)) {
        setProblem(tr("Enter a valid file name."));
        return;
    }
    if (mode() == SaveFile) {
        preflight(std::nullopt);
        return;
    }
    const bool directory = mode() == SelectDirectory;
    const QString path = directory && m_name.isEmpty() ? m_folder : picker::childPath(m_folder, m_name);
    run([path, directory](const picker::Stopped &) {
        const auto error = directory ? picker::checkDirectory(path) : picker::checkOpen(path);
        return [path, error](FilePicker &picker) {
            if (error.isEmpty()) {
                picker.finish(path);
            } else {
                picker.setProblem(error);
            }
        };
    }, Checking, path);
}

void FilePicker::replace()
{
    if (active() && m_state == Idle && m_overwrite) {
        preflight(m_overwrite);
    }
}

void FilePicker::preflight(const std::optional<picker::Destination> &confirmed)
{
    const QString leaf = picker::withSuffix(m_name, m_options.defaultSuffix, m_options.acceptedSuffixes);
    run([folder = m_folder, leaf, confirmed](const picker::Stopped &) {
        const auto check = picker::checkSave(folder, leaf);
        return [check, confirmed](FilePicker &picker) {
            picker.m_overwrite.reset();
            if (!check.error.isEmpty()) {
                picker.setProblem(check.error);
            } else if (confirmed && check.destination != *confirmed) {
                if (check.destination.exists) {
                    picker.m_overwrite = check.destination;
                }
                picker.setProblem(tr("The destination changed. Review it before accepting."));
            } else if (!confirmed && check.destination.exists) {
                picker.m_overwrite = check.destination;
                picker.setProblem({});
            } else {
                picker.finish(check.destination.path, QVariant::fromValue(check.destination));
            }
        };
    // Escape can still dismiss the overwrite substep during the Replace check.
    }, Checking, picker::childPath(m_folder, leaf), confirmed.has_value());
}

QStringList FilePicker::filters() const
{
    QStringList result;
    for (const auto &filter : m_options.filters) {
        result.append(filter.label);
    }
    result.append(tr("All files"));
    return result;
}

void FilePicker::setFilter(int filter)
{
    if (filter >= 0 && filter <= m_options.filters.size() && m_filter != filter) {
        m_filter = filter;
        rebuildRows();
        emit stateChanged();
    }
}

void FilePicker::setSearch(const QString &search)
{
    if (search != m_search) {
        m_search = search;
        rebuildRows();
        emit stateChanged();
    }
}

void FilePicker::setShowHidden(bool show)
{
    if (show != m_showHidden) {
        m_showHidden = show;
        rebuildRows();
        emit stateChanged();
    }
}

void FilePicker::sortBy(Sort column, bool descending)
{
    m_sort = column;
    m_descending = descending;
    rebuildRows();
}

void FilePicker::rebuildRows(std::optional<QList<picker::Entry>> entries)
{
    const auto &source = entries ? *entries : m_entries;
    QList<QRegularExpression> patterns;
    if (m_filter < m_options.filters.size()) {
        for (const auto &pattern : m_options.filters.at(m_filter).patterns) {
            patterns.append(QRegularExpression::fromWildcard(pattern, picker::nameCase(),
                                                               QRegularExpression::NonPathWildcardConversion));
        }
    }
    QList<int> rows;
    rows.reserve(source.size());
    for (int i = 0; i < source.size(); ++i) {
        const auto &entry = source.at(i);
        if ((!m_showHidden && entry.hidden) || !entry.name.contains(m_search, Qt::CaseInsensitive)) {
            continue;
        }
        const bool directory = entry.kind == picker::Kind::Directory;
        if (directory || (mode() != SelectDirectory && (patterns.isEmpty() ||
            std::any_of(patterns.cbegin(), patterns.cend(), [&](const QRegularExpression &pattern) {
                return pattern.match(entry.name).hasMatch();
            })))) {
            rows.append(i);
        }
    }

    QCollator collator;
    collator.setCaseSensitivity(picker::nameCase());
    std::sort(rows.begin(), rows.end(), [&](int left, int right) {
        const auto &a = source.at(left);
        const auto &b = source.at(right);
        const bool aDir = a.kind == picker::Kind::Directory;
        const bool bDir = b.kind == picker::Kind::Directory;
        if (aDir != bDir) {
            return aDir;
        }
        if (!aDir && m_sort == BySize && a.size != b.size) {
            return m_descending ? a.size > b.size : a.size < b.size;
        }
        if (m_sort == ByModified && a.modified != b.modified) {
            return m_descending ? a.modified > b.modified : a.modified < b.modified;
        }
        const int order = collator.compare(a.name, b.name);
        if (order == 0) {
            return m_descending ? a.name > b.name : a.name < b.name;
        }
        return m_descending ? order > 0 : order < 0;
    });
    beginResetModel();
    if (entries) {
        m_entries = std::move(*entries);
    }
    m_rows = std::move(rows);
    endResetModel();
}

int FilePicker::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QVariant FilePicker::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size()) {
        return {};
    }
    const auto &entry = m_entries.at(m_rows.at(index.row()));
    switch (role) {
    case NameRole: return entry.name;
    case DirectoryRole: return entry.kind == picker::Kind::Directory;
    case KindRole:
        switch (entry.kind) {
        case picker::Kind::Directory: return tr("Folder");
        case picker::Kind::File: return tr("File");
        case picker::Kind::BrokenLink: return tr("Broken link");
        default: return tr("Unavailable");
        }
    case SizeRole: return entry.kind == picker::Kind::File ? QVariant(entry.size) : QVariant{};
    case ModifiedRole: return entry.modified;
    default: return {};
    }
}

QHash<int, QByteArray> FilePicker::roleNames() const
{
    return {{NameRole, "entryName"}, {DirectoryRole, "directory"}, {KindRole, "entryKind"},
            {SizeRole, "byteSize"}, {ModifiedRole, "modified"}};
}

} // namespace drivelink::gui
