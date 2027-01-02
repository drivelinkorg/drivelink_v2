#include "app_settings.hpp"
#include "app_updater.hpp"
#include "connection.hpp"
#include "firmware_updater.hpp"
#include "options.hpp"
#include "register.hpp"
#include "safety_keys.hpp"
#include "screenshots.hpp"
#include "settings_file.hpp"
#include "style.hpp"
#include <QGuiApplication>
#include <QIcon>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QScreen>
#include <cstdio>

// The static DriveLink.Shell module's C++ types (PlotItem).
void qml_register_types_DriveLink_Shell();

#ifdef _WIN32
#include <windows.h>
// A Windows GUI program (the installer's build) has no console. Started from
// one, print there; output already redirected (a pipe or file) is kept.
static void attachParentConsole() {
    const auto valid=[](DWORD id) {const HANDLE h=GetStdHandle(id);return h!=nullptr && h!=INVALID_HANDLE_VALUE;};
    if(valid(STD_OUTPUT_HANDLE) || valid(STD_ERROR_HANDLE) || !AttachConsole(ATTACH_PARENT_PROCESS)) {return;}
    std::FILE *ignored=nullptr;
    freopen_s(&ignored,"CONOUT$","w",stdout);
    freopen_s(&ignored,"CONOUT$","w",stderr);
}
#endif

// --out renders the shell without a display; the platform is chosen before the application exists.
static bool prepareRender(int argc,char **argv) {
    bool render=false;
    for(int i=1;i<argc;++i) {if(qstrcmp(argv[i],"--out")==0 || qstrncmp(argv[i],"--out=",6)==0) {render=true;}}
    if(render) {
        if(qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {qputenv("QT_QPA_PLATFORM","offscreen");}
        if(qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND")) {qputenv("QT_QUICK_BACKEND","software");}
    }
    return render;
}
// The window buttons and DISARM are at its right end: on a screen without room for the start size, start maximized.
static void fitToScreen(QQuickWindow &window) {
    const QSize room=window.screen()->availableSize();
    if(window.width()>room.width() || window.height()>room.height()) {
        window.setMinimumSize(window.minimumSize().boundedTo(room*0.9));
        window.resize(window.size().boundedTo(room*0.9));window.showMaximized();
    }
}
static void connectDevice(drivelink::gui::LocalConnection &connection,const drivelink::gui::Options &options) {
    if(options.agentLink) {
        if(options.clientName) {connection.setClientName(*options.clientName);}
        // agent-connect lists the agent's devices from the Agent tab instead of connecting.
        if(!options.kind.lobby) {connection.connectAgent(options.agentAddress,options.agentToken,options.agentDevice.value_or(QString()),false);}
    }
    if(options.endpoint) {connection.connectTo(*options.endpoint,options.baud);}
}

int main(int argc,char **argv) {
#ifdef _WIN32
    attachParentConsole();
#endif
    Q_INIT_RESOURCE(qmake_DriveLink_Shell);
    Q_INIT_RESOURCE(drivelink_gui_shell_raw_qml_0);
    qml_register_types_DriveLink_Shell();
    drivelink::gui::registerModulePanels();
    const bool render=prepareRender(argc,argv);
    QGuiApplication app(argc,argv);app.setApplicationName("DriveLink");
    // Wayland takes the icon from the desktop file of this name.
    QGuiApplication::setDesktopFileName("drivelink");
    const auto options=drivelink::gui::readOptions(app,render);
    if(!options) {
        if(!options.error().isEmpty()) {std::fprintf(stderr,"%s\n",qPrintable(options.error()));}
        return 2;
    }
    // Before anything reads the settings.
    if(!render) {drivelink::gui::prepareSettings(options->settings.value_or(drivelink::gui::defaultSettingsPath()),drivelink::gui::appVersion());}
    drivelink::gui::LocalConnection connection;
    if(options->settings) {connection.setSettingsPath(*options->settings);}
    drivelink::gui::AppSettings appSettings(connection.settingsPath());
    // Screenshots render both themes without saving the user's choice.
    appSettings.setPersistent(!render);
    drivelink::gui::AppUpdater appUpdater(connection.settingsPath(),drivelink::gui::appVersion(),
                                          drivelink::gui::libraryUpdates(drivelink::gui::appVersion(),!render));
    drivelink::gui::FirmwareUpdater firmwareUpdater(connection,connection.settingsPath(),drivelink::gui::appVersion(),
                                                    drivelink::gui::libraryFirmware(drivelink::gui::appVersion()),!render);
    drivelink::gui::SafetyKeys keys;
    QObject::connect(&keys,&drivelink::gui::SafetyKeys::escapeRequested,&connection,&drivelink::gui::Connection::disarm);
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("connection",&connection);
    engine.rootContext()->setContextProperty("safetyKeys",&keys);
    engine.rootContext()->setContextProperty("appSettings",&appSettings);
    engine.rootContext()->setContextProperty("appUpdater",&appUpdater);
    engine.rootContext()->setContextProperty("firmwareUpdater",&firmwareUpdater);
    if(!drivelink::gui::installStyle(engine)) {return 2;}
#ifndef _WIN32
    // Windows takes it from the program (drivelink-gui.rc).
    QGuiApplication::setWindowIcon(QIcon(":/DriveLink/brand/drivelink-icon.png"));
#endif
    engine.loadFromModule("DriveLink.Shell","Shell");
    if(engine.rootObjects().isEmpty()) {return 2;}
    // Theme.dark follows the Settings page's choice (dark, light or the OS).
    auto *theme=engine.singletonInstance<QObject *>("DriveLink.Style","Theme");
    if(!theme) {return 2;}
    auto applyTheme=[&] {theme->setProperty("dark",appSettings.dark());};
    applyTheme();
    QObject::connect(&appSettings,&drivelink::gui::AppSettings::themeChanged,theme,applyTheme);
    auto *window=qobject_cast<QQuickWindow *>(engine.rootObjects().front());
    if(!window) {return 2;}
    if(!render) {fitToScreen(*window);}
    connectDevice(connection,*options);
    if(!render) {
        appUpdater.start();
        const int result=app.exec();
        // After an update on Ubuntu, with the same options. On Windows the setup opens the app.
        if(!appUpdater.restartProgram().isEmpty()) {QProcess::startDetached(appUpdater.restartProgram(),app.arguments().mid(1));}
        return result;
    }
    drivelink::gui::Screenshots screenshots(*options,connection,firmwareUpdater,appSettings,*window);
    return screenshots.start()?app.exec():2;
}
