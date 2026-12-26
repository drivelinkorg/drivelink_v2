#include "app_settings.hpp"
#include "file_jobs.hpp"
#include "file_picker.hpp"
#include "test_support.hpp"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QQmlExpression>
#include <QSignalSpy>
#include <array>

using namespace drivelink::gui;
using namespace drivelink::gui::test;
using namespace Qt::StringLiterals;

namespace {

FilePickerOptions options(const QString &folder, FilePicker::Mode mode = FilePicker::OpenFile)
{
    FilePickerOptions result;
    result.mode = mode;
    result.title = u"Choose a file"_s;
    result.initialFolder = QUrl::fromLocalFile(folder);
    return result;
}

int findRow(const FilePicker &picker, const QString &name)
{
    const auto role = picker.roleNames().key("entryName");
    for (int row = 0; row < picker.rowCount(); ++row) {
        if (picker.index(row).data(role).toString() == name) {
            return row;
        }
    }
    return -1;
}

void acceptPath(FilePicker &picker, const QSignalSpy &finished, const QString &expected)
{
    const auto previous = finished.count();
    picker.accept();
    QTRY_COMPARE(finished.count(), previous + 1);
    QCOMPARE(finished.last().at(1).toUrl().toLocalFile(), expected);
}

} // namespace

class FilePickerTest : public QObject {
    Q_OBJECT

private slots:
    void paths()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto folder = dir.path();
        const auto file = picker::childPath(folder, u"<é> 100% #2.json"_s);
        const auto encoded = QUrl::fromLocalFile(file).toEncoded();
        QCOMPARE(picker::localPath(QUrl::fromEncoded(encoded)), file);
        QCOMPARE(picker::enteredPath(folder, QString::fromLatin1(encoded)), file);
        QCOMPARE(picker::enteredPath(folder, u"other/../café.txt"_s), folder + u"/other/../café.txt"_s);
        QCOMPARE(picker::parentPath(file), folder);
        QVERIFY(picker::localPath(QUrl(u"file:relative"_s)).isEmpty());
        QVERIFY(picker::localPath(QUrl(u"https://host/file"_s)).isEmpty());
        QVERIFY(picker::localPath(QUrl(u"file:///path?query"_s)).isEmpty());
        QVERIFY(!picker::validLeaf(u"../file"_s));
        QCOMPARE(picker::withSuffix(u"run.JSON"_s, u".tune.json"_s, {u".json"_s}), u"run.JSON"_s);
        QCOMPARE(picker::withSuffix(u"run"_s, u".tune.json"_s, {u".json"_s}), u"run.tune.json"_s);
#ifdef Q_OS_WIN
        const QString unc = u"//server/share/folder with spaces"_s;
        QCOMPARE(picker::localPath(QUrl::fromLocalFile(picker::displayPath(unc))), unc);
        QCOMPARE(picker::parentPath(unc), u"//server/share/"_s);
        QVERIFY(picker::parentPath(u"//server/share/"_s).isEmpty());
        QVERIFY(picker::enteredPath(folder, u"C:relative"_s).isEmpty());
        QVERIFY(!picker::validLeaf(u"NUL.txt"_s));
        QVERIFY(!picker::validLeaf(u"trailing. "_s));
#else
        QVERIFY(picker::validLeaf(u"linux:name\\with backslash"_s));
        QVERIFY(picker::localPath(QUrl(u"file://remote/path"_s)).isEmpty());
        QDir root(folder);
        QVERIFY(root.mkpath("outer/nested"));
        QVERIFY(QFile::link(root.filePath("outer/nested"), root.filePath("alias")));
        QVERIFY(writeFile(root.filePath("outer/test.json")));
        const auto viaAlias = picker::enteredPath(folder, u"alias/../test.json"_s);
        QVERIFY(picker::checkOpen(picker::localPath(QUrl::fromLocalFile(viaAlias))).isEmpty());
#endif
    }

    void browsingAndModes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        QVERIFY(root.mkdir("sub"));
        QVERIFY(writeFile(root.filePath("a.json"), "123"));
        QVERIFY(writeFile(root.filePath("b.json"), "12345"));
        QVERIFY(writeFile(root.filePath("other.txt")));
#ifndef Q_OS_WIN
        QVERIFY(writeFile(root.filePath(".hidden.json")));
        QVERIFY(QFile::link(root.filePath("missing"), root.filePath("broken.json")));
#endif
        FilePicker picker;
        QSignalSpy finished(&picker, &FilePicker::finished);
        auto request = options(dir.path());
        request.filters = {{u"JSON"_s, {u"*.json"_s}}};
        const auto id = picker.begin(request, this, nullptr);
        QVERIFY(id > 0);
        QCOMPARE(picker.begin(request, this, nullptr), 0);
        QTRY_COMPARE(picker.folder(), dir.path());
        QCOMPARE(findRow(picker, u"sub"_s), 0);
        QVERIFY(findRow(picker, u"other.txt"_s) < 0);
#ifndef Q_OS_WIN
        QVERIFY(findRow(picker, u".hidden.json"_s) < 0);
        QVERIFY(findRow(picker, u"broken.json"_s) >= 0);
        picker.setShowHidden(true);
        QVERIFY(findRow(picker, u".hidden.json"_s) >= 0);
#endif
        picker.sortBy(FilePicker::BySize, true);
        QCOMPARE(findRow(picker, u"sub"_s), 0);
        QVERIFY(findRow(picker, u"b.json"_s) < findRow(picker, u"a.json"_s));
        picker.setSearch(u"other"_s);
        QCOMPARE(picker.rowCount(), 0);
        picker.setFilter(1);
        QCOMPARE(picker.rowCount(), 1);
        picker.chooseRow(0, true);
        QCOMPARE(picker.name(), u"other.txt"_s);
        QCOMPARE(finished.count(), 0);
        picker.setSearch({});

        picker.chooseRow(findRow(picker, u"sub"_s), true);
        QTRY_COMPARE(picker.folder(), root.filePath("sub"));
        QVERIFY(picker.canGoBack());
        QCOMPARE(picker.rowCount(), 0);
        QVERIFY(picker.problem().isEmpty());
        picker.navigate(root.filePath("missing"));
        QTRY_VERIFY(!picker.loading());
        QVERIFY(!picker.problem().isEmpty());
        QCOMPARE(picker.folder(), root.filePath("sub"));
        picker.back();
        QTRY_COMPARE(picker.folder(), dir.path());
        picker.forward();
        QTRY_COMPARE(picker.folder(), root.filePath("sub"));
        picker.up();
        QTRY_COMPARE(picker.folder(), dir.path());

        picker.dropUrls({QUrl(u"https://example.invalid/file"_s)});
        QVERIFY(!picker.problem().isEmpty());
        picker.dropUrls({QUrl::fromLocalFile(root.filePath("a.json")), QUrl::fromLocalFile(root.filePath("b.json"))});
        QVERIFY(!picker.problem().isEmpty());
        picker.dropUrls({QUrl::fromLocalFile(root.filePath("a.json"))});
        QTRY_COMPARE(picker.name(), u"a.json"_s);
        QCOMPARE(finished.count(), 0);
        acceptPath(picker, finished, root.filePath("a.json"));
        QCOMPARE(finished.first().at(0).toInt(), id);

        request.mode = FilePicker::SelectDirectory;
        QVERIFY(picker.begin(request, this, nullptr) > 0);
        QTRY_VERIFY(picker.canAccept());
        QCOMPARE(picker.rowCount(), 1);
        picker.createDirectory(u"nested"_s);
        QTRY_COMPARE(picker.folder(), root.filePath("nested"));
        QCOMPARE(finished.count(), 1);
        acceptPath(picker, finished, root.filePath("nested"));
    }

    void saveAndSettings()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        QVERIFY(root.mkdir("chosen"));
        const auto folder = root.filePath("chosen");
        const auto target = folder + u"/runs.tune.json"_s;
        QVERIFY(writeFile(target));
        AppSettings settings(root.filePath("gui.ini"));
        FilePicker picker;
        picker.setSettings(&settings);
        auto request = options(folder, FilePicker::SaveFile);
        request.suggestedName = u"runs"_s;
        request.defaultSuffix = u".tune.json"_s;
        request.acceptedSuffixes = {u".json"_s};
        request.settingsKey = u"tune-save"_s;
        QSignalSpy finished(&picker, &FilePicker::finished);
        const auto offerReplace = [&] {
            if (picker.begin(request, this, nullptr) == 0 || !waitFor([&] { return picker.canAccept(); })) {
                return false;
            }
            picker.accept();
            return waitFor([&] { return picker.overwritePath() == picker::displayPath(target); });
        };

        QVERIFY(offerReplace());
        QVERIFY(writeFile(target, "changed size"));
        picker.replace();
        QTRY_VERIFY(!picker.checking() && !picker.problem().isEmpty());
        QCOMPARE(picker.overwritePath(), picker::displayPath(target));
        picker.escape();
        QVERIFY(picker.active());
        QVERIFY(picker.overwritePath().isEmpty());
        picker.cancel();
        QCOMPARE(finished.count(), 1);
        QVERIFY(finished.last().at(1).toUrl().isEmpty());
        QVERIFY(settings.pickerFolder(request.settingsKey).isEmpty());

        QVERIFY(offerReplace());
        picker.setName(u"new.JSON"_s);
        QVERIFY(picker.overwritePath().isEmpty());
        picker.replace();
        QCOMPARE(finished.count(), 1);
        acceptPath(picker, finished, folder + u"/new.JSON"_s);
        QVERIFY(!QFile::exists(folder + u"/new.JSON"_s));

        AppSettings loaded(settings.path());
        QCOMPARE(loaded.pickerFolder(request.settingsKey).toLocalFile(), folder);
        loaded.setPersistent(false);
        picker.setSettings(&loaded);
        request.initialFolder = QUrl::fromLocalFile(root.filePath("missing"));
        QVERIFY(picker.begin(request, this, nullptr) > 0);
        QTRY_COMPARE(picker.folder(), folder);
        picker.navigate(dir.path());
        QTRY_COMPARE(picker.folder(), dir.path());
        acceptPath(picker, finished, root.filePath("runs.tune.json"));
        AppSettings screenshotCheck(settings.path());
        QCOMPARE(screenshotCheck.pickerFolder(request.settingsKey).toLocalFile(), folder);
    }

    void supersededIo()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        QVERIFY(root.mkdir("elsewhere"));
        const auto file = root.filePath("input.txt");
        QVERIFY(writeFile(file));
        BlockedIo stalled;
        FilePicker picker;
        picker.setBeforeIoForTest(stalled.hook(file));
        QSignalSpy finished(&picker, &FilePicker::finished);
        auto request = options(dir.path());
        request.suggestedName = u"input.txt"_s;
        auto owner = std::make_unique<QObject>();
        const auto stale = picker.begin(request, owner.get(), nullptr);
        QVERIFY(stale > 0);
        QTRY_VERIFY(picker.canAccept());
        picker.accept();
        QTRY_VERIFY(stalled.started());
        QVERIFY(picker.checking());
        owner.reset();
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(0).toInt(), stale);
        QVERIFY(finished.first().at(1).toUrl().isEmpty());

        request.initialFolder = QUrl::fromLocalFile(root.filePath("elsewhere"));
        const auto current = picker.begin(request, this, nullptr);
        QVERIFY(current > 0 && current != stale);
        QTRY_COMPARE(picker.folder(), root.filePath("elsewhere"));
        stalled.unblock();
        picker.navigate(dir.path());
        QTRY_COMPARE(picker.folder(), dir.path());
        QCOMPARE(finished.count(), 1);
        picker.cancel();
        QCOMPARE(finished.count(), 2);
        QCOMPARE(finished.last().at(0).toInt(), current);
    }

    void fileJobs()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("a.json");
        const auto checked = [&] { return picker::checkSave(dir.path(), u"a.json"_s).destination; };

        // The atomic writer: only over what the picker showed, never half a file.
        const auto absent = checked();
        QCOMPARE(writeAtomically(path, "one", absent), QString());
        QVERIFY(!writeAtomically(path, "two", absent).isEmpty()); // it has appeared since
        const auto shown = checked();
        QVERIFY(writeFile(path, "changed size"));
        QVERIFY(!writeAtomically(path, "two", shown).isEmpty());
        QVERIFY(!writeAtomically(path, "two", checked(), [] { return true; }).isEmpty());
        QCOMPARE(readFile(path), "changed size"_ba);
        QCOMPARE(writeAtomically(path, "two", checked()), QString());
        QCOMPARE(readFile(path), "two"_ba);
        QVERIFY(!writeAtomically(dir.filePath("missing/a.json"), "x").isEmpty());
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files), QStringList{u"a.json"_s});
        QCOMPARE(checkedTarget(QVariant::fromValue(shown)), std::optional(shown));
        QVERIFY(!checkedTarget({}));
        QCOMPARE(chosenPath(QUrl::fromLocalFile(path).toString()), path);
        QCOMPARE(chosenPath(path), path);
        QVERIFY(chosenPath(u"https://host/a.json"_s).isEmpty());

        FileJobs jobs;
        std::array<BlockedIo, FileJobs::kMaxJobs> stalled;
        QStringList done;
        const auto start = [&](const QString &name, FileJobs::Kind kind = FileJobs::Write) {
            jobs.start(kind, dir.filePath(name),
                       [thread = QThread::currentThread()](const picker::Stopped &stopped) {
                           return QThread::currentThread() == thread ? u"wrong thread"_s : stopped() ? u"stopped"_s : u"ok"_s;
                       },
                       [&, name](const QString &result) {
                           QCOMPARE(QThread::currentThread(), thread());
                           done << name + u' ' + result;
                       });
        };
        for (int i = 0; i < FileJobs::kMaxJobs; ++i) {
            const auto name = QString::number(i);
            QVERIFY(jobs.blocked(dir.filePath(name)).isEmpty());
            jobs.setBeforeIoForTest(stalled[size_t(i)].hook(dir.filePath(name)));
            start(name);
        }
        // Each keeps its path until it ends, and no fifth starts meanwhile.
        QVERIFY(jobs.holds(dir.filePath("0")) && !jobs.holds(dir.filePath("4")));
        QVERIFY(jobs.blocked(dir.filePath("0")) != jobs.blocked(dir.filePath("4")));
        QVERIFY(!jobs.blocked(dir.filePath("4")).isEmpty());
        QTRY_VERIFY(stalled[0].started());
        jobs.stop(dir.filePath("0"));
        QVERIFY(jobs.holds(dir.filePath("0")));
        stalled[0].unblock();
        QTRY_COMPARE(done, QStringList{u"0 stopped"_s});
        QVERIFY(!jobs.holds(dir.filePath("0")) && jobs.blocked(dir.filePath("4")).isEmpty());
        // Closing: the writes end and their results arrive without the event loop.
        for (auto &one : stalled) {
            one.unblock();
        }
        jobs.finishWrites();
        done.sort();
        QCOMPARE(done, (QStringList{u"0 stopped"_s, u"1 ok"_s, u"2 ok"_s, u"3 ok"_s}));

        // An owner that goes takes its callback along; it doesn't wait for a read.
        BlockedIo reading;
        QElapsedTimer leaving;
        {
            FileJobs gone;
            gone.setBeforeIoForTest(reading.hook(path));
            gone.start(FileJobs::Read, path, [](const picker::Stopped &) { return 0; }, [&](int) { done << u"late"_s; });
            QTRY_VERIFY(reading.started());
            leaving.start();
        }
        QVERIFY(leaving.elapsed() < FileJobs::kFinishMs / 2);
        reading.unblock();
        QTest::qWait(50);
        QVERIFY(!done.contains(u"late"_s));
    }

    void largeDirectory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QDir root(dir.path());
        constexpr int entries = 6000;
        for (int i = 0; i < entries; ++i) {
            QVERIFY(writeFile(root.filePath(QStringLiteral("file-%1.txt").arg(i))));
        }
        FilePicker picker;
        QVERIFY(picker.begin(options(dir.path()), this, nullptr) > 0);
        QTRY_COMPARE_WITH_TIMEOUT(picker.rowCount(), entries, 15000);
        picker.setSearch(u"file-5999"_s);
        QCOMPARE(picker.rowCount(), 1);
        picker.chooseRow(0, true);
        QCOMPARE(picker.name(), u"file-5999.txt"_s);
    }

    void shellFocus()
    {
        initShellResources();
        Fixture fixture;
        ShellWindow shell;
        ConnectionFailureLog failure(shell.connection);
        QVERIFY(shell.show(1280, 720));
        auto *window = shell.window;
        auto *picker = shellPicker(window);
        QVERIFY(picker);
        shell.connection.connectTo(fixture.endpoint);
        QVERIFY(waitFor([&] { return shell.connection.ready() && shell.connection.armEnabled(); }));
        window->setProperty("page", 2);
        QVERIFY(waitFor([&] { return shownItem(window, "tunePage") != nullptr; }));
        QVERIFY(armAndWait(shell.connection));
        const auto baseline = fixture.disarms();
        QVERIFY(baseline >= 0);
        QSignalSpy ordinary(&shell.keys, &SafetyKeys::escapeRequested);
        QSignalSpy focused(&shell.keys, &SafetyKeys::pickerEscapeRequested);
        QSignalSpy finished(picker, &FilePicker::finished);

        auto *launcher = shownItem(window, "navTune");
        auto *surface = window->findChild<QQuickItem *>("embeddedFilePicker");
        auto *path = window->findChild<QQuickItem *>("pickerPath");
        auto *disarm = shownItem(window, "disarmButton");
        QVERIFY(launcher && surface && path && disarm);
        auto request = options(shell.dir.path(), FilePicker::SaveFile);
        request.suggestedName = u"existing.txt"_s;
        QVERIFY(writeFile(shell.dir.filePath(request.suggestedName)));
        const auto windowCount = QGuiApplication::topLevelWindows().size();
        QQmlContext context(QQmlEngine::contextForObject(window));
        context.setContextProperty("pickerRequest", QVariant::fromValue(request));
        context.setContextProperty("pickerOwner", this);
        context.setContextProperty("pickerLauncher", launcher);
        QQmlExpression open(&context, window, "openFilePicker(pickerRequest, pickerOwner, pickerLauncher)");
        const int requestId = open.evaluate().toInt();
        QVERIFY2(!open.hasError(), qPrintable(open.error().toString()));
        QVERIFY(requestId > 0);
        QTRY_VERIFY(picker->canAccept() && surface->hasActiveFocus());
        QCOMPARE(QGuiApplication::topLevelWindows().size(), windowCount);
        QVERIFY(shownItem(window, "pageScrim"));
        QVERIFY(disarm->isEnabled());
        QVERIFY(!disarm->property("showEscapeHint").toBool());
        QVERIFY(shownItem(window, "tunePage")->property("blocked").toBool());
        QTest::keyClick(window, Qt::Key_F5);
        QVERIFY(!shell.connection.tuneRunning());
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(path->hasActiveFocus());

        picker->accept();
        QTRY_VERIFY(!picker->overwritePath().isEmpty());
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(focused.count(), 1);
        QVERIFY(picker->active());
        QVERIFY(picker->overwritePath().isEmpty());
        QTest::keyPress(window, Qt::Key_Escape);
        QTRY_VERIFY(launcher->hasActiveFocus());
        QKeyEvent repeat(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier, {}, true);
        QCoreApplication::sendEvent(window, &repeat);
        QTest::keyRelease(window, Qt::Key_Escape);
        QCOMPARE(focused.count(), 2);
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(0).toInt(), requestId);
        QCOMPARE(ordinary.count(), 0);
        QCOMPARE(fixture.disarms(), baseline);

        BlockedIo stalled;
        picker->setBeforeIoForTest(stalled.hook(shell.dir.filePath(request.suggestedName)));
        QVERIFY(picker->begin(request, this, launcher) > 0);
        QTRY_VERIFY(picker->canAccept());
        picker->accept();
        QTRY_VERIFY(stalled.started());
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, sceneCenter(disarm));
        QVERIFY(waitFor([&] { return shell.connection.armState() == 0; }));
        QVERIFY(picker->active() && picker->checking());
        QVERIFY(fixture.disarms() > baseline);

        // From the status bar (outside the picker), Esc still takes the
        // ordinary route, and the blocked check can't publish afterwards.
        for (int step = 0; step < 80 && !disarm->hasActiveFocus(); ++step) {
            QTest::keyClick(window, Qt::Key_Tab);
        }
        QTRY_VERIFY(disarm->hasActiveFocus());
        QVERIFY(disarm->property("showEscapeHint").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(ordinary.count(), 1);
        QCOMPARE(finished.count(), 2);
        QVERIFY(finished.last().at(1).toUrl().isEmpty());
        stalled.unblock();

        QVERIFY(picker->begin(request, this, launcher) > 0);
        shell.connection.disconnectDevice();
        QVERIFY(waitFor([&] { return !shell.connection.closing(); }));
        QCOMPARE(finished.count(), 3);
        QVERIFY(finished.last().at(1).toUrl().isEmpty());
    }

    void dropAndKeyboard()
    {
        initShellResources();
        ShellWindow shell;
        QVERIFY(shell.show(1280, 720));
        auto *window = shell.window;
        auto *picker = shellPicker(window);
        QVERIFY(picker);
        const auto file = shell.dir.filePath("drop.txt");
        QVERIFY(writeFile(file));
        QSignalSpy finished(picker, &FilePicker::finished);
        QVERIFY(picker->begin(options(shell.dir.path()), this, nullptr) > 0);
        QTRY_VERIFY(!picker->loading());
        auto *surface = shownItem(window, "embeddedFilePicker");
        QVERIFY(surface);
        const QPointF point = sceneCenter(surface);
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(file)});
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        QDragEnterEvent drag(point, Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton, {});
#else
        QDragEnterEvent drag(point.toPoint(), Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton, {});
#endif
        QCoreApplication::sendEvent(window, &drag);
        QDropEvent drop(point, Qt::CopyAction | Qt::MoveAction, &mime, Qt::LeftButton, {});
        QCoreApplication::sendEvent(window, &drop);
        QTRY_COMPARE(picker->name(), u"drop.txt"_s);
        QVERIFY(!drop.isAccepted());
        QCOMPARE(finished.count(), 0);
        auto *rows = shownItem(window, "pickerRows");
        QVERIFY(rows);
        rows->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Home);
        QTest::keyClick(window, Qt::Key_Return);
        QCOMPARE(finished.count(), 0);
        auto *accept = shownItem(window, "pickerAccept");
        QVERIFY(accept && accept->isEnabled());
        accept->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Return);
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(1).toUrl().toLocalFile(), file);
        QCOMPARE(window->activeFocusItem()->objectName(), u"pickerFallbackFocus"_s);
    }
};

QTEST_MAIN(FilePickerTest)
#include "test_file_picker.moc"
