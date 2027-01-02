#pragma once
// Shared by the GUI tests: waiting on the event loop, finding QML items by
// objectName, the Shell window, an isolated vdev with a scenario control
// file, and the layouts the cases build on it.
#include "connection.hpp"
#include "file_picker.hpp"
#include "register.hpp"
#include "safety_keys.hpp"
#include "style.hpp"
#include "test_paths.hpp"
#include <drivelink/protocol/gen/type_system.hpp>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef near
#undef far
#endif
#include <QDebug>

// The static DriveLink.Shell module's C++ types (PlotItem).
void qml_register_types_DriveLink_Shell();

namespace drivelink::gui::test {
inline void registerShellTypes() {
    static const bool registered=(qml_register_types_DriveLink_Shell(),drivelink::gui::registerModulePanels(),true);
    (void)registered;
}
namespace defs=drivelink::protocol::defs;
#ifdef DRIVELINK_GUI_BENCH_TESTS
inline QString benchContention() {
    auto path=qEnvironmentVariable("DRIVELINK_BENCH_LOCK");
    if(path.isEmpty()) {
        QProcess git;
        git.start(QStringLiteral("git"), {QStringLiteral("-C"), QString::fromUtf8(paths::repoRoot),
                  QStringLiteral("worktree"), QStringLiteral("list"), QStringLiteral("--porcelain"), QStringLiteral("-z")});
        if(!git.waitForFinished(5000) || git.exitCode()!=0) return QStringLiteral("Cannot resolve the shared bench lock");
        const auto record=git.readAllStandardOutput().split('\0').value(0);
        if(!record.startsWith("worktree ")) return QStringLiteral("Cannot locate the primary Git worktree");
        path=QDir(QString::fromUtf8(record.mid(9))).filePath(QStringLiteral("build/hil/bench.lock"));
    }
    if(QDir::isRelativePath(path)) return QStringLiteral("DRIVELINK_BENCH_LOCK requires an absolute path");
    if(QFile::exists(path)) return QStringLiteral("Bench lock held at %1").arg(path);
    if(QFile::exists(QFileInfo(path).dir().filePath(QStringLiteral("bench-recovery.json"))))
        return QStringLiteral("Bench recovery is pending");
    return {};
}
#endif
inline bool waitFor(const std::function<bool()> &condition,int timeout=8000) {
    QElapsedTimer elapsed;elapsed.start();
    while(!condition() && elapsed.elapsed()<timeout) {QCoreApplication::processEvents();QTest::qWait(10);}
    return condition();
}
// Presses ARM once, unless the test just did, and waits until the device is
// armed and `ready` holds.
inline bool armAndWait(Connection &c,const std::function<bool()> &ready={},int timeout=8000) {
    if(!c.arming()) {c.arm();}
    return waitFor([&]{return c.armState()==1 && (!ready || ready());},timeout);
}
class ConnectionFailureLog {
public:
    explicit ConnectionFailureLog(LocalConnection &connection)
        : m_connection(connection), m_subscription(QObject::connect(&connection, &Connection::notification,
              [&list=toasts](const QString &text, int) {list << text;})) {}
    ~ConnectionFailureLog() {
        QObject::disconnect(m_subscription);
        if (!QTest::currentTestFailed()) {return;}
        const auto snapshot = m_connection.snapshot();
        const auto status = snapshot ? snapshot->status : std::nullopt;
        QStringList overruns;
        if (status) {
            for (const auto &loop : status->overruns) {
                overruns << QString("%1=%2").arg(unsigned(loop.loop_id)).arg(loop.overruns);
            }
        }
        qWarning().noquote() << "arm state" << m_connection.armState()
            << "disarm reason" << (status ? int(status->last_disarm_reason) : -1)
            << m_connection.reason() << "loop overruns" << overruns.join(", ")
            << "arm blocked reason" << m_connection.armBlockedReason()
            << "last error" << m_connection.lastError()["text"].toString()
            << "toasts" << toasts.join(" | ");
    }
    ConnectionFailureLog(const ConnectionFailureLog &) = delete;
    ConnectionFailureLog &operator=(const ConnectionFailureLog &) = delete;
    QStringList toasts;

private:
    LocalConnection &m_connection;
    QMetaObject::Connection m_subscription;
};
inline QQuickItem *visualChild(QQuickItem *parent,const QString &name) {
    if(parent->objectName()==name) {return parent;}
    for(auto *child:parent->childItems()) {if(auto *found=visualChild(child,name)) {return found;}}
    return nullptr;
}
// The visible item with this objectName in the window, or nullptr.
inline QQuickItem *shownItem(QQuickWindow *window,const QString &name) {
    auto *item=visualChild(window->contentItem(),name);
    return item && item->isVisible()?item:nullptr;
}
// An item's point in the scene, fx of the way across and half way down.
inline QPoint sceneCenter(QQuickItem *item,double fx=0.5) {return item->mapToScene({item->width()*fx,item->height()/2}).toPoint();}
// The Shell as main.cpp loads it: the style, then `connection`, `safetyKeys`
// and any more context objects, then the module. The window, or nullptr
// when the style or the Shell did not load.
inline QQuickWindow *loadShell(QQmlApplicationEngine &engine,Connection &connection,SafetyKeys &keys,
                               std::initializer_list<std::pair<const char *,QObject *>> more={}) {
    if(!installStyle(engine)) {return nullptr;}
    engine.rootContext()->setContextProperty("connection",&connection);
    engine.rootContext()->setContextProperty("safetyKeys",&keys);
    for(const auto &[name,object]:more) {engine.rootContext()->setContextProperty(name,object);}
    engine.loadFromModule("DriveLink.Shell","Shell");
    return engine.rootObjects().isEmpty()?nullptr:qobject_cast<QQuickWindow *>(engine.rootObjects().front());
}
// Keeps a picture of the window in both themes in the folder DRIVELINK_TEST_SHOTS; without it only changes the theme.
inline bool shotInBothThemes(QQmlApplicationEngine &engine,QQuickWindow *window,const char *name) {
    const auto folder=qEnvironmentVariable("DRIVELINK_TEST_SHOTS");
    auto *theme=engine.singletonInstance<QObject *>("DriveLink.Style","Theme");
    for(const bool dark:{false,true}) {
        theme->setProperty("dark",dark);
        QTest::qWait(folder.isEmpty()?0:150);
        if(!folder.isEmpty() && !window->grabWindow().save(QStringLiteral("%1/%2-%3.png").arg(folder,name,dark?"dark":"light"))) {return false;}
    }
    return true;
}
// Clicks this item once it is shown and enabled.
inline bool clickItem(QQuickWindow *window,const QString &name) {
    const auto item=[&]() -> QQuickItem * {auto *found=shownItem(window,name);return found && found->isEnabled()?found:nullptr;};
    if(!waitFor([&]{return item()!=nullptr;})) {return false;}
    QTest::qWait(50); // positioners lay out on polish
    if(!item()) {return false;}
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,sceneCenter(item()));
    return true;
}
// The Shell on a LocalConnection with its own settings file, with Esc wired
// to DISARM as main.cpp wires it unless asked not to.
struct ShellWindow {
    QTemporaryDir dir;
    LocalConnection connection;
    SafetyKeys keys;
    QQmlApplicationEngine engine;
    QQuickWindow *window=nullptr;
    explicit ShellWindow(bool escapeDisarms=true) {
        connection.setSettingsPath(dir.filePath("gui.ini"));
        if(escapeDisarms) {QObject::connect(&keys,&SafetyKeys::escapeRequested,&connection,&Connection::disarm);}
    }
    // Loads the Shell, at this size when one is given; false when it did not load.
    bool load(int width=0,int height=0) {
        window=loadShell(engine,connection,keys);
        if(window && width>0) {window->resize(width,height);}
        return window!=nullptr;
    }
    // Loads, shows and activates it, for real key and mouse input.
    bool show(int width,int height) {
        if(!load(width,height)) {return false;}
        window->show();
        if(!QTest::qWaitForWindowExposed(window)) {return false;}
        window->requestActivate();
        return true;
    }
    // Shows it at 1920 x 1080, connects to the endpoint and waits (15 s)
    // until ARM is enabled with this instance configured.
    bool showConnected(const QString &endpoint,InstanceKey instance) {
        if(!show(1920,1080)) {return false;}
        connection.connectTo(endpoint);
        return waitFor([&]{return connection.armEnabled() && connection.snapshot()->configured.contains(instance);},15000);
    }
};
inline bool writeFile(const QString &path, QByteArrayView contents = "example")
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents.data(), contents.size()) == contents.size();
}
inline QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray();
}
// Holds the file work on one path at its start (a drive that hangs), up to 15 s.
struct BlockedIo {
    struct Barrier {
        QSemaphore release;
        std::atomic<bool> entered = false;
    };
    std::shared_ptr<Barrier> barrier = std::make_shared<Barrier>();

    ~BlockedIo() { unblock(); }
    void unblock() { barrier->release.release(); }
    bool started() const { return barrier->entered.load(); }
    auto hook(const QString &target) const {
        return [target, barrier = barrier](const QString &path) {
            if (path == target) {
                barrier->entered = true;
                barrier->release.tryAcquire(1, 15000);
            }
        };
    }
};
inline FilePicker *shellPicker(QQuickWindow *window)
{
    return window->property("fileSelection").value<FilePicker *>();
}
// Opens the picker with this button by keyboard, as the focus shows afterwards.
inline bool opensPicker(QQuickWindow *window,const QString &name) {
    auto *button=shownItem(window,name);auto *picker=shellPicker(window);
    if(!button || !button->isEnabled()) {return false;}
    button->forceActiveFocus(Qt::TabFocusReason);QTest::keyClick(window,Qt::Key_Space);
    return waitFor([&]{return picker->active() && !picker->loading();});
}
// The picker is open for an image: ARM is off, and refused if it is sent.
inline bool pickerBlocksArm(QQuickWindow *window,LocalConnection &c) {
    if(!shellPicker(window)->active() || c.armEnabled() || !c.armBlockedReason().contains("file picker")) {return false;}
    c.arm();
    return !c.arming() && c.armState()==0;
}
// Esc in the picker cancels it and sends no DISARM.
inline bool escapeCancelsPicker(QQuickWindow *window) {
    QTest::keyClick(window,Qt::Key_Escape);
    return waitFor([&]{return !shellPicker(window)->active();});
}
// Chooses this file in the open picker, over an existing one too.
inline bool pickFile(FilePicker &picker,const QString &path) {
    const auto folder=picker::parentPath(path);
    if(!waitFor([&]{return picker.active() && !picker.loading();})) {return false;}
    picker.navigate(folder);
    if(!waitFor([&]{return !picker.loading() && picker.folder()==folder;})) {return false;}
    picker.setName(picker::leafName(path));
    if(!waitFor([&]{return picker.canAccept();})) {return false;}
    picker.accept();
    return waitFor([&]{
        if(!picker.overwritePath().isEmpty() && !picker.checking()) {picker.replace();}
        return !picker.active();
    });
}
// An image as the review gets it, once its job has read the file.
inline QVariantMap finishedInspection(Connection &c,void (Connection::*finished)(QVariantMap),const std::function<QVariantMap()> &start) {
    std::optional<QVariantMap> image;
    const auto watch=QObject::connect(&c,finished,[&](const QVariantMap &view) {image=view;});
    if(const auto first=start();!first["reading"].toBool()) {image=first;}
    waitFor([&]{return image.has_value();});
    QObject::disconnect(watch);
    return image.value_or(QVariantMap{{"ok",false},{"problem","the inspection did not finish"}});
}
inline QVariantMap inspected(Connection &c,const QString &file) {
    return finishedInspection(c,&Connection::imageInspected,[&] {return c.inspectImage(file);});
}
inline QVariantMap inspectedAux(Connection &c,const QString &key,const QString &file) {
    return finishedInspection(c,&Connection::auxImageInspected,[&] {return c.inspectAuxImage(key,file);});
}
// One SET of the given parameters.
inline void setParams(Client &c,std::initializer_list<std::pair<Ref,uint32_t>> params) {
    std::vector<Ref> refs;std::vector<uint32_t> values;
    for(const auto &[ref,value]:params) {refs.push_back(ref);values.push_back(value);}
    c.set(refs,values);
}
// imu.i2c and its bus on vdev's simulated I2C sensors: a BNO055 at 0x28 or an
// MPU6050 at 0x68.
inline constexpr uint8_t kImuI2c=48,kBusI2c=0x41;
inline uint8_t addImu(Client &c,uint8_t loop,bool mpu6050=false) {
    const auto bus=c.add(kBusI2c,"bus",loop).instance;const auto imu=c.add(kImuI2c,"imu",loop).instance;
    // bus.i2c unit 0, sda 8 and scl 9; imu.i2c's bus ref, address and model.
    setParams(c,{{{kBusI2c,bus,1},0},{{kBusI2c,bus,2},8},{{kBusI2c,bus,3},9},{{kImuI2c,imu,8},uint32_t(kBusI2c)<<8|bus},
                 {{kImuI2c,imu,3},mpu6050?0x68u:0x28u},{{kImuI2c,imu,102},mpu6050?1u:0u}});
    return imu;
}
// The velocity plant the Tune and Command cases drive: `driven` (mock PWM),
// `enc` (an encoder on it) and `drive` (cascade_pid on both).
struct Plant { uint8_t driven=0,enc=0,drive=0; };
inline Plant addPlant(Client &c) {
    Plant p;
    p.driven=c.add(112,"driven",0).instance;p.enc=c.add(113,"enc",0).instance;p.drive=c.add(32,"drive",0).instance;
    setParams(c,{{{113,p.enc,1},112u<<8|p.driven},{{32,p.drive,1},112u<<8|p.driven},{{32,p.drive,2},113u<<8|p.enc}});
    return p;
}
// Loop 0 at 100 Hz: a desktop vdev at 1 kHz can stall the loop after ARM.
inline void at100Hz(Client &c) {setParams(c,{{{5,0,1},100}});}
struct Fixture {
    QTemporaryDir directory;
    QProcess process;
    QString endpoint;
    QByteArray output;
    uint64_t sequence=0;
    explicit Fixture(bool safe=false,bool pty=false,bool bench=false,int linkTrialMs=0,const char *psram=nullptr,
                     const char *board=nullptr,const QStringList &more={}) {
        QStringList args={"--port","0","--state",directory.path()+"/state","--scenario-file",directory.path()+"/control"};
        if(safe) {args<<"--safe-mode";}
        if(pty) {args<<"--pty";}
        if(bench) {args<<"--allow-crash";} // BENCH_STALL
        if(linkTrialMs>0) {args<<"--link-trial-ms"<<QString::number(linkTrialMs);}
        if(psram) {args<<"--psram"<<QString::fromUtf8(psram);}
        if(board) {args<<"--board"<<QString::fromUtf8(board);}
        args<<more;
        process.start(QString::fromUtf8(paths::vdev),args);
        try {
            if(!process.waitForStarted(10000)) {throw std::runtime_error("vdev did not start");}
            QElapsedTimer ready;ready.start();
            while(!process.canReadLine() && ready.elapsed()<10000) {
                if(!process.waitForReadyRead(std::max<int>(1,10000-int(ready.elapsed())))) {break;}
            }
            if(!process.canReadLine()) {throw std::runtime_error("vdev did not print READY");}
            endpoint=QString::fromUtf8(process.readLine()).trimmed().mid(6);
            if(!endpoint.startsWith("tcp://") && !endpoint.startsWith("serial://")) {throw std::runtime_error("bad vdev endpoint");}
            if(!safe && !more.contains("--core-version")) { // an older one takes none of this
                SessionOptions opts;opts.timeout=std::chrono::milliseconds(5000);
                Session s(endpoint.toStdString(),opts);Client c(s);auto info=c.info();
                std::vector<Ref> refs;std::vector<uint32_t> values;
                for(const auto &loop:info.loops) {refs.push_back({5,loop.id,1});values.push_back(10);}
                refs.push_back({0,0,defs::system::kWatchdogMs});values.push_back(1000);c.set(refs,values);
                // A reboot must retain the desktop scheduling allowance too.
                // Otherwise the reconnect case silently returns to a 1 kHz loop
                // with an 8 ms group-swap deadline and a 200 ms watchdog.
                c.system(5);
            }
        } catch(const std::exception &e) {
            qWarning("Fixture setup failed: %s",e.what());
            process.kill();process.waitForFinished(10000);
            throw;
        } catch(...) {
            process.kill();process.waitForFinished(10000);
            throw;
        }
    }
    ~Fixture() {
        process.kill();process.waitForFinished(10000);
        if (QTest::currentTestFailed()) {
            const auto diagnostics = process.readAllStandardError();
            if (!diagnostics.isEmpty()) { qWarning().noquote() << QString::fromUtf8(diagnostics); }
        }
    }
    void command(const QString &action) {
        const auto temp=directory.path()+"/next";QFile file(temp);
        if(!file.open(QIODevice::WriteOnly)) {throw std::runtime_error("cannot write control");}
        file.write((QString::number(++sequence)+" "+action+"\n").toUtf8());file.close();
        const auto path=directory.path()+"/control";
        // On Windows, vdev's 100 ms scenario poll opens `control` with
        // std::ifstream without FILE_SHARE_DELETE, so remove/rename can fail
        // transiently with a sharing violation.
        QElapsedTimer publish;publish.start();
        bool published=false;
        while(publish.elapsed()<1000) {
            if((!QFile::exists(path) || QFile::remove(path)) && QFile::rename(temp,path)) {published=true;break;}
            QTest::qWait(10);
        }
        if(!published) {
            qWarning("Fixture::command(%s): cannot publish control",qPrintable(action));
            throw std::runtime_error("cannot publish control");
        }
        const auto acknowledgement=(QString("SCENARIO %1 %2\n").arg(sequence).arg(action.section(' ',0,0))).toUtf8();
        const auto refusal=QString("REFUSED %1 ").arg(sequence).toUtf8(); // an unknown action or bad arguments
        // The 100 ms poll is not a scheduling guarantee. Wait for this command's
        // acknowledgement, emitted after its effect and stats-file close.
        const auto acknowledged=waitFor([&]{
            output+=process.readAllStandardOutput();output.replace("\r\n","\n");
            return output.contains(acknowledgement) || output.contains(refusal) || process.state()==QProcess::NotRunning;
        });
        if(!acknowledged || !output.contains(acknowledgement)) {
            const auto msg=(QString("vdev did not acknowledge %1: %2 %3")
                .arg(sequence).arg(QString::fromUtf8(output),QString::fromUtf8(process.readAllStandardError()))).toStdString();
            qWarning("Fixture::command(%s): %s",qPrintable(action),msg.c_str());
            throw std::runtime_error(msg);
        }
        output.clear();
    }
    QByteArray stats() {
        command("stats");QFile file(directory.path()+"/control.stats");
        if(!file.open(QIODevice::ReadOnly)) {throw std::runtime_error("acknowledged stats file missing");}
        return file.readAll().replace("\r\n","\n");
    }
    // DISARM requests so far. The other counters move by themselves (keepalives).
    int disarms() {return counter("disarms ");}
    // The SETs the virtual device has answered.
    int sets() {return counter("sets ");}
    int counter(const QByteArray &name) {
        const auto text=stats();const auto at=text.indexOf(name);
        return at<0?-1:text.mid(at+name.size(),text.indexOf('\n',at)-at-name.size()).toInt();
    }
    GroupList groupsAfterDisconnect() const {
        // The GUI has closed its socket, but vdev may still be releasing
        // its single client slot. Retry only the new connection's reads.
        SessionOptions options;
        options.timeout=std::chrono::milliseconds(500);
        options.read_retries=0;
        options.periodic_time=false;
        QElapsedTimer handoff;handoff.start();
        for(;;) {
            try {
                Session observer(endpoint.toStdString(),options);
                return Client(observer).groups();
            } catch(const Error &e) {
                if((e.kind!=ErrorKind::Connection && e.kind!=ErrorKind::Timeout) || handoff.elapsed()>=3000) {throw;}
            }
            QTest::qWait(25);
        }
    }
    // Lays the device out through its own session, saves and requests REBOOT.
    // Callers can then wait for the configured device through their connection.
    void configureAndReboot(const std::function<void(Client &)> &setup) {
        Session s(endpoint.toStdString());Client c(s);c.info();setup(c);c.system(5);c.system(8);
    }
    void configure(const std::function<void(Client &)> &setup) {
        configureAndReboot(setup);
        QTest::qWait(150);
    }
    void multiLoop() {
        {Session s(endpoint.toStdString());Client c(s);c.info();const auto extra=c.add(5,"extra").instance;
         const std::array<Ref,2> refs{{{5,extra,1},{5,extra,2}}};const std::array<uint32_t,2> values{{10,1}};
         c.set(refs,values);c.add(112,"first",0);c.add(112,"second",extra);c.system(5);c.system(8);}
        QTest::qWait(150);
    }
};
// Regression guard for issue #130 (Windows MinGW + Qt 6.12): Windows catches
// FLS thread-exit access violations in Qt6Core.dll (destroy_current_thread_data)
// after WerFault pauses the process, so CTest exits 0 unless we observe the
// first-chance exception via a Vectored Exception Handler.
class QtCoreFaultGuard {
public:
#ifdef _WIN32
    QtCoreFaultGuard() {
        s_faults.store(0,std::memory_order_relaxed);
        HMODULE mod=::GetModuleHandleW(L"Qt6Core.dll");
        if(!mod) {mod=::GetModuleHandleW(L"Qt6Cored.dll");}
        if(mod) {
            const auto base=reinterpret_cast<uintptr_t>(mod);
            const auto *dos=reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
            const auto *nt=reinterpret_cast<const IMAGE_NT_HEADERS *>(base+size_t(dos->e_lfanew));
            s_base.store(base,std::memory_order_relaxed);
            s_end.store(base+size_t(nt->OptionalHeader.SizeOfImage),std::memory_order_relaxed);
        } else {
            s_base.store(0,std::memory_order_relaxed);
            s_end.store(0,std::memory_order_relaxed);
        }
        m_handle=::AddVectoredExceptionHandler(1,&QtCoreFaultGuard::handler);
    }
    ~QtCoreFaultGuard() {
        if(m_handle) {::RemoveVectoredExceptionHandler(m_handle);}
    }
    int faults() const {return s_faults.load(std::memory_order_relaxed);}
private:
    static LONG CALLBACK handler(PEXCEPTION_POINTERS info) {
        if(info && info->ExceptionRecord && info->ExceptionRecord->ExceptionCode==EXCEPTION_ACCESS_VIOLATION) {
            const auto addr=reinterpret_cast<uintptr_t>(info->ExceptionRecord->ExceptionAddress);
            const auto base=s_base.load(std::memory_order_relaxed);
            const auto end=s_end.load(std::memory_order_relaxed);
            if(addr>=base && addr<end) {s_faults.fetch_add(1,std::memory_order_relaxed);}
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    void *m_handle=nullptr;
    static inline std::atomic<uintptr_t> s_base{0};
    static inline std::atomic<uintptr_t> s_end{0};
    static inline std::atomic<int> s_faults{0};
#else
    int faults() const {return 0;}
#endif
};

} // namespace drivelink::gui::test

// The Shell module's resources and C++ types, for a test that loads it.
inline void initShellResources() {
    Q_INIT_RESOURCE(qmake_DriveLink_Shell);
    Q_INIT_RESOURCE(drivelink_gui_shell_raw_qml_0);drivelink::gui::test::registerShellTypes();
}
