#pragma once

#include "picker_filesystem.hpp"

#include <QAbstractListModel>
#include <QFutureWatcher>
#include <QPointer>
#include <QQuickItem>
#include <QtQml/qqmlregistration.h>
#include <optional>

namespace drivelink::gui {

class AppSettings;

struct FilePickerFilter {
    Q_GADGET
    QML_VALUE_TYPE(filePickerFilter)
    QML_STRUCTURED_VALUE
    Q_PROPERTY(QString label MEMBER label)
    Q_PROPERTY(QStringList patterns MEMBER patterns)

public:
    QString label;
    QStringList patterns;
    friend bool operator==(const FilePickerFilter &, const FilePickerFilter &) = default;
};

struct FilePickerOptions {
    Q_GADGET
    QML_VALUE_TYPE(filePickerOptions)
    QML_STRUCTURED_VALUE
    Q_PROPERTY(int mode MEMBER mode)
    Q_PROPERTY(QString title MEMBER title)
    Q_PROPERTY(QString actionLabel MEMBER actionLabel)
    Q_PROPERTY(QList<drivelink::gui::FilePickerFilter> filters MEMBER filters)
    Q_PROPERTY(QUrl initialFolder MEMBER initialFolder)
    Q_PROPERTY(QString suggestedName MEMBER suggestedName)
    Q_PROPERTY(QString defaultSuffix MEMBER defaultSuffix)
    Q_PROPERTY(QStringList acceptedSuffixes MEMBER acceptedSuffixes)
    Q_PROPERTY(QString settingsKey MEMBER settingsKey)

public:
    int mode = 0;
    QString title;
    QString actionLabel;
    QList<FilePickerFilter> filters;
    QUrl initialFolder;
    QString suggestedName;
    QString defaultSuffix;
    QStringList acceptedSuffixes;
    QString settingsKey;
};

// A single owner-bound selection. It does not read or write the chosen
// contents and has no dependency on Connection or the requesting workflow.
class FilePicker : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *settings READ settings WRITE setSettings FINAL)
    Q_PROPERTY(bool active READ active NOTIFY activeChanged FINAL)
    Q_PROPERTY(int mode READ mode NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString title READ title NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString actionLabel READ actionLabel NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString folder READ folder NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString pathText READ pathText NOTIFY stateChanged FINAL)
    Q_PROPERTY(QVariantList breadcrumbs READ breadcrumbs NOTIFY stateChanged FINAL)
    Q_PROPERTY(QVariantList places READ places NOTIFY placesChanged FINAL)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY stateChanged FINAL)
    Q_PROPERTY(QStringList filters READ filters NOTIFY stateChanged FINAL)
    Q_PROPERTY(int filter READ filter WRITE setFilter NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString search READ search WRITE setSearch NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool loading READ loading NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool checking READ checking NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString problem READ problem NOTIFY stateChanged FINAL)
    Q_PROPERTY(QString overwritePath READ overwritePath NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canAccept READ canAccept NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canGoBack READ canGoBack NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canGoForward READ canGoForward NOTIFY stateChanged FINAL)
    Q_PROPERTY(bool canGoUp READ canGoUp NOTIFY stateChanged FINAL)

public:
    enum Mode { OpenFile, SaveFile, SelectDirectory };
    Q_ENUM(Mode)
    enum Sort { ByName, BySize, ByModified };
    Q_ENUM(Sort)

    explicit FilePicker(QObject *parent = nullptr);
    ~FilePicker() override;

    // Returns zero if busy or the request is invalid. An admitted request
    // emits finished exactly once, with an empty URL for cancellation.
    Q_INVOKABLE int begin(const FilePickerOptions &options, QObject *owner, QQuickItem *launcher);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void escape();
    Q_INVOKABLE void navigate(const QString &directory);
    Q_INVOKABLE void enterPath(const QString &text);
    Q_INVOKABLE void pathEdited();
    Q_INVOKABLE void back();
    Q_INVOKABLE void forward();
    Q_INVOKABLE void up();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void sortBy(Sort column, bool descending);
    Q_INVOKABLE void chooseRow(int row, bool activate);
    Q_INVOKABLE void dropUrls(const QList<QUrl> &urls);
    Q_INVOKABLE void createDirectory(const QString &leaf);
    Q_INVOKABLE void accept();
    Q_INVOKABLE void replace();
    // During finished(): the destination an accepted Save checked, for the
    // writer to compare again (FileJobs, gui_file_picker/D-10). Opaque in QML,
    // and undefined for every other result.
    Q_INVOKABLE QVariant acceptedTarget() const { return m_acceptedTarget; }

    QObject *settings() const;
    void setSettings(QObject *settings);
    bool active() const { return m_requestId != 0; }
    int mode() const { return m_options.mode; }
    QString title() const { return m_options.title; }
    QString actionLabel() const { return m_options.actionLabel; }
    QString folder() const { return m_folder; }
    QString pathText() const { return picker::displayPath(m_folder); }
    QVariantList breadcrumbs() const;
    QVariantList places() const;
    QString name() const { return m_name; }
    void setName(const QString &name);
    QStringList filters() const;
    int filter() const { return m_filter; }
    void setFilter(int filter);
    QString search() const { return m_search; }
    void setSearch(const QString &search);
    bool showHidden() const { return m_showHidden; }
    void setShowHidden(bool show);
    bool loading() const { return m_state == Loading; }
    bool checking() const { return m_state == Checking; }
    QString problem() const { return m_problem; }
    QString overwritePath() const;
    bool canAccept() const;
    bool canGoBack() const { return m_historyIndex > 0; }
    bool canGoForward() const { return m_historyIndex + 1 < m_history.size(); }
    bool canGoUp() const { return !picker::parentPath(m_folder).isEmpty(); }

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Tests block at the actual worker boundary. The hook is copied into
    // the job and must not refer to objects owned by the GUI thread.
    using BeforeIo = std::function<void(const QString &)>;
    void setBeforeIoForTest(BeforeIo hook) { m_beforeIo = std::move(hook); }

signals:
    void activeChanged();
    void stateChanged();
    void placesChanged();
    void finished(int requestId, const QUrl &url, QQuickItem *launcher);

private:
    using Delivery = std::function<void(FilePicker &)>;
    using Work = std::function<Delivery(const picker::Stopped &)>;
    using Watcher = QFutureWatcher<Delivery>;
    enum State { Idle, Loading, Checking };
    enum Role { NameRole = Qt::UserRole + 1, DirectoryRole, KindRole, SizeRole, ModifiedRole };

    void finish(const QString &path, const QVariant &target = {});
    void run(Work work, State state, const QString &path, bool keepOverwrite = false);
    void startPending();
    void discardWork();
    void discoverVolumes();
    void rebuildRows(std::optional<QList<picker::Entry>> entries = std::nullopt);
    void go(const QString &path, int historyIndex = -1);
    void showFolder(picker::Listing listing, int historyIndex, const QString &candidate);
    void setProblem(const QString &problem);
    void choosePath(const QString &path, bool fromDrop);
    void preflight(const std::optional<picker::Destination> &confirmed);

    QPointer<AppSettings> m_settings;
    QPointer<QQuickItem> m_launcher;
    QMetaObject::Connection m_ownerDestroyed;
    FilePickerOptions m_options;
    int m_nextId = 0;
    int m_requestId = 0;
    State m_state = Idle;
    QString m_folder;
    QString m_retryFolder;
    QString m_name;
    QString m_search;
    QString m_problem;
    QStringList m_history;
    int m_historyIndex = -1;
    QList<picker::Entry> m_entries;
    QList<int> m_rows;
    int m_filter = 0;
    Sort m_sort = ByName;
    bool m_descending = false;
    bool m_showHidden = false;
    std::optional<picker::Destination> m_overwrite;
    QVariant m_acceptedTarget;

    QList<picker::Place> m_standard;
    QList<picker::Place> m_volumes;
    QFutureWatcher<QList<picker::Place>> m_volumeScan;
    QList<Watcher *> m_running;
    Work m_pending;
    quint64 m_generation = 0;
    BeforeIo m_beforeIo;
};

} // namespace drivelink::gui
