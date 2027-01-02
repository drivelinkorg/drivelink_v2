#include "firmware_updater.hpp"
#include "screenshots.hpp"
#include <QCoreApplication>
#include <QImage>
#include <QStringList>
#include <algorithm>
#include <cstdio>

namespace drivelink::gui {
Screenshots::Screenshots(const Options &options,LocalConnection &connection,FirmwareUpdater &firmware,AppSettings &settings,QQuickWindow &window)
    :m_options(options),m_connection(connection),m_firmware(firmware),m_settings(settings),m_window(window),m_directory(options.out) {}

bool Screenshots::start() {
    if(!m_directory.mkpath(".")) {return false;}
    m_timeout.setSingleShot(true);m_timeout.setInterval(30000);
    connect(&m_timeout,&QTimer::timeout,this,[this] {
        std::fprintf(stderr,"Screenshot timed out: %s (arm: %s; command: %s)\n",qPrintable(m_connection.lastError().value("message").toString()),
                     qPrintable(m_connection.armBlockedReason()),qPrintable(m_connection.commandBlocked()));
        QCoreApplication::exit(2);
    });
    m_timeout.start();
    addShellStage();
    if(m_options.kind.update || m_options.kind.auxUpdate) {addFirmwareStages();}
    if(screen("restore")) {addRestoreStages();}
    if(screen("aux-controllers")) {addAuxPageStage();}
    if(screen("layout-auto-assign") || screen("layout-assign-all") || screen("layout-assign-all-review")) {addAssignStages();}
    addLeaseStages();
    addOutcomeStages();
    if(m_options.kind.layout) {addLayoutStages();}
    if(m_options.kind.monitor && !m_options.commanded.empty()) {addCommandStages();}
    if(m_options.kind.tune) {addTuneStages();}
    if(m_options.kind.liveEdit) {addLiveEditStages();}
    if(m_options.kind.monitor) {addMonitorStage();}
    addSettleStage();
    connect(&m_connection,&Connection::disconnected,this,[this] {if(m_captured) {QCoreApplication::quit();}});
    m_poll.setInterval(50);
    connect(&m_poll,&QTimer::timeout,this,[this] {poll();});
    m_poll.start();
    return true;
}
void Screenshots::addStage(std::function<bool()> ready,std::function<void()> action) {
    m_stages.push_back({std::move(ready),std::move(action)});
}
void Screenshots::poll() {
    // Scripts sequence on this line (the revoked screen waits for it before another client takes the lease).
    if(m_options.agentLink && m_options.takeLease && !m_options.kind.agentTab && !m_mineAnnounced && m_connection.lease().value("mine").toBool()) {
        m_mineAnnounced=true;std::printf("GUI LEASE MINE\n");std::fflush(stdout);
    }
    while(m_stage<m_stages.size() && m_stages[m_stage].ready()) {m_stages[m_stage].action();++m_stage;}
    if(m_stage<m_stages.size()) {return;}
    m_poll.stop();
    if(!capture()) {QCoreApplication::exit(2);return;}
    m_captured=true;
    // quit() would ask the window, which stays open during an installation. The updater cancels it as it goes.
    if(m_firmware.installing()) {QCoreApplication::exit(0);return;}
    if(m_connection.linked()) {m_connection.disconnectDevice();} else {QCoreApplication::quit();}
}
bool Screenshots::capture() {
    for(const QSize size:{QSize(2560,1440),QSize(1920,1080)}) {
        m_window.resize(size);
        if(screen("device-settings")) {showSettingsCard();}
        for(const bool dark:{true,false}) {
            m_settings.setTheme(dark?QStringLiteral("dark"):QStringLiteral("light"));
            QCoreApplication::processEvents();
            const auto image=m_window.grabWindow();
            const auto name=QString("%1-%2x%3-%4.png").arg(m_options.screen).arg(size.width()).arg(size.height()).arg(dark?"dark":"light");
            if(image.isNull() || image.size()!=size || !image.save(m_directory.filePath(name))) {return false;}
            std::printf("%s %dx%d\n",qPrintable(name),image.width(),image.height());
        }
    }
    return true;
}
void Screenshots::showSettingsCard() {
    if(auto *card=m_window.findChild<QObject *>("settingsCard")) {card->setProperty("expanded",true);}
    // Lays the page out at this size; the opened card reaches the page a pass later.
    for(int pass=0;pass<2;++pass) {QCoreApplication::processEvents();(void)m_window.grabWindow();}
    if(auto *page=m_window.findChild<QObject *>("devicePage")) {QMetaObject::invokeMethod(page,"showSettings");}
}
void Screenshots::openDialog(const char *name) {
    if(auto *dialog=m_window.findChild<QObject *>(name)) {QMetaObject::invokeMethod(dialog,"open");}
}
QObject *Screenshots::layoutDialogs() const {return m_window.property("layoutDialogs").value<QObject *>();}

// The device is there in the expected state; then the page is shown, with what is open on it.
void Screenshots::addShellStage() {
    addStage([this] {
        if(m_connection.ready() && m_connection.snapshot()->status && !m_announced) {
            m_announced=true;std::printf("GUI READY\n");std::fflush(stdout);
        }
        return deviceShown();
    },[this] {
        if(m_options.kind.agentTab) {showAgentTab();return;}
        if(m_options.agentLink && m_options.takeLease) {m_connection.takeLease();}
        showScreen();
        openOnScreen();
    });
}
bool Screenshots::deviceShown() const {
    if(m_options.kind.standalone && !m_options.linked()) {return true;}
    if(screen("connect")) {return true;}
    if(screen("agent-failure")) {return !m_connection.agentFailure().isEmpty();}
    if(m_options.expected=="lost") {return m_connection.linkLost();}
    if(!m_connection.ready() || !m_connection.snapshot()->status) {return false;}
    if(m_options.expected=="fault" && m_connection.armState()!=2) {return false;}
    if(m_options.expected=="safe" && !m_connection.safeMode()) {return false;}
    return true;
}
// The Agent tab as a user leaves it: address and token typed, the listing asked for.
void Screenshots::showAgentTab() {
    if(auto *connectPage=m_window.findChild<QObject *>("connectPage")) {connectPage->setProperty("tab",2);}
    if(!m_options.agentLink) {return;}
    if(auto *field=m_window.findChild<QObject *>("agentAddress")) {field->setProperty("text",m_options.agentAddress);}
    if(auto *field=m_window.findChild<QObject *>("agentToken")) {field->setProperty("text",m_options.agentToken);}
    if(m_options.kind.lobby) {m_connection.listAgent(m_options.agentAddress,m_options.agentToken);}
}
void Screenshots::showScreen() {
    const auto &kind=m_options.kind;
    m_window.setProperty("page",kind.layout?1:kind.monitor?3:kind.tune?2:kind.update || kind.auxUpdate || screen("restore")?int(pageNames().indexOf("firmware"))-1:std::max(0,int(pageNames().indexOf(m_options.screen))-1));
    if(kind.monitor) {showMonitorPlots();}
    if(kind.layout && m_options.select) {m_connection.selectNode(*m_options.select);}
}
void Screenshots::openOnScreen() {
    if(screen("layout-review")) {m_window.setProperty("reviewOpen",true);}
    if(screen("layout-add-instance")) {QMetaObject::invokeMethod(layoutDialogs(),"openAddInstance");}
    if(screen("layout-add-loop")) {QMetaObject::invokeMethod(layoutDialogs(),"openAddLoop");}
    if(screen("drawer")) {m_window.setProperty("drawerOpen",true);}
    if(screen("dialog")) {openDialog("shellDialog");}
    if(screen("rename")) {openDialog("renameDialog");}
    if(screen("reset")) {openDialog("resetDialog");}
    if(screen("unsaved") || screen("notice")) {m_connection.rename(QStringLiteral("bench-left"));}
    // A live change made by this window (Unsaved), next to the staged limit.
    if(screen("device-settings")) {m_connection.setParamText(QStringLiteral("0:0:3"),QStringLiteral("20"));}
}
// Like the user's clicks: rates first, then each signal (a refused one shows its refusal).
void Screenshots::showMonitorPlots() {
    auto &monitor=m_connection.monitorView();
    monitor.setWindowSeconds(m_options.window);
    for(const auto &rate:m_options.rate.split(',',Qt::SkipEmptyParts)) {
        const auto parts=rate.split(':');
        if(parts.size()==2) {monitor.setRate(parts[0].toInt(),parts[1].toInt());}
    }
    for(const auto &key:m_options.plot.split(',',Qt::SkipEmptyParts)) {monitor.toggleSignal(key);}
}

// Ready with the first aux's live status, or at once when it is only staged.
// The running one has its board chosen, for its drive levels.
void Screenshots::addAuxPageStage() {
    addStage([this] {
        return m_connection.auxNode().value("staged").toBool() ||
            (m_connection.auxUpdateStatus() && !m_connection.auxStatus().value("state").toString().isEmpty());
    },[this] {
        if(const auto node=m_connection.auxNode();!node.value("staged").toBool()) {
            m_connection.declareAuxBoard(node.value("key").toString(),int(hwcaps::BoardId::Esp32s3AuxDevkitSpi));
        }
    });
}
void Screenshots::addAssignStages() {
    addStage([] {return true;},[this] {openAssign();});
    if(screen("layout-assign-all")) {return;}
    addStage([this] {return m_connection.layout().contains("hardwareProposal");},[this] {
        const auto proposal=m_connection.layout().value("hardwareProposal").toMap();
        if(proposal.value("changes").toList().isEmpty()) {
            std::fprintf(stderr,"Auto-assign screenshot needs proposed changes: %s\n",qPrintable(proposal.value("problem").toString()));
            QCoreApplication::exit(2);
        }
    });
}
void Screenshots::openAssign() {
    m_connection.declareAuxBoard(QStringLiteral("72:0"),int(hwcaps::BoardId::Esp32s3AuxDevkitSpi));
    if(screen("layout-auto-assign")) {
        QMetaObject::invokeMethod(layoutDialogs(),"openHardwareAllocation");
        QStringList fieldKeys;
        const auto fields=m_connection.layout().value("hardware").toMap().value("fields").toList();
        for(const auto &field:fields) {fieldKeys<<field.toMap().value("key").toString();}
        m_connection.previewHardwareAllocation(fieldKeys);
        return;
    }
    QMetaObject::invokeMethod(layoutDialogs(),"openAssignAll");
    if(screen("layout-assign-all")) {return;}
    QStringList instances;
    for(const auto &row:m_connection.hardwareInstances()) {
        const auto fields=row.toMap();
        if(fields.value("unset").toInt()>0) {instances<<fields.value("key").toString();}
    }
    m_connection.previewHardwareAssignAll(instances,false);
}

// Remote screens. The lobby listing ends ok or failed; a failed connect is
// captured by the first stage; the others follow the lease: the agent's
// Lease events are the truth, so each waits for what it shows.
void Screenshots::addLeaseStages() {
    if(m_options.kind.lobby) {
        addStage([this] {const auto state=m_connection.agentListing().value("state").toString();return state=="ok" || state=="failed";});
    }
    if(m_options.takeLease && m_options.agentLink && !m_options.kind.agentTab) {
        addStage([this] {return m_connection.lease().value("mine").toBool();});
    }
    if(screen("lease-take")) {
        addStage([this] {return m_connection.lease().value("holderId").toInt()!=0 && !m_connection.lease().value("mine").toBool();},
                 [this] {openDialog("takeLeaseDialog");});
    }
    if(screen("lease-release")) {
        addStage([this] {return m_connection.lease().value("mine").toBool();},[this] {openDialog("releaseLeaseDialog");});
    }
    if(screen("revoked")) {
        // The script makes another client take the lease; the dialog opens by itself.
        addStage([this] {return m_connection.lease().value("revoked").toBool();});
    }
    // The Device page's Clients card refreshes after the first ClientList.
    if(m_options.agentLink && screen("device")) {
        addStage([this] {return !m_connection.clients().isEmpty();});
    }
}
// What the change made on the first stage leads to.
void Screenshots::addOutcomeStages() {
    if(screen("unsaved") || screen("notice")) {
        addStage([this] {return m_connection.unsaved() && m_connection.deviceName()=="bench-left" && !m_connection.configBusy();},
                 [this] {if(screen("notice")) {m_connection.reboot();}});
    }
    if(screen("device-settings")) {
        addStage([this] {return m_connection.unsaved() && m_connection.deviceSettings().value("unsaved").toBool();});
    }
    if(screen("notice")) {
        addStage([this] {return m_connection.ready() && m_connection.rebootNotice().value("visible").toBool();});
    }
}
void Screenshots::addLayoutStages() {
    // The custom panel tab of the selected instance, once it has live data.
    if(m_options.panel) {
        addStage([this] {return !m_connection.layout().value("panel").toString().isEmpty() && m_connection.live().value("telemetry").toBool();},
                 [this] {if(auto *page=m_window.findChild<QObject *>("layoutPage")) {page->setProperty("tab",1);}});
    }
    // An action with its outcome under the row (sent once, like a click).
    if(m_options.action.isEmpty()) {return;}
    const auto row=[this] {return m_connection.actionTable().row(m_options.action);};
    addStage([this,row] {
        return !row().isEmpty() && row().value("blocked").toString().isEmpty() && m_connection.live().value("telemetry").toBool();
    },[this] {m_connection.runAction(m_options.action,{},{});});
    addStage([row] {const auto state=row().value("result").toMap().value("state").toString();return !state.isEmpty() && state!="running";});
}
// Another client holds the lease, so one live param edit is held unsent for
// the operator's confirmation (the dialog opens by itself).
void Screenshots::addLiveEditStages() {
    const auto key=m_options.liveEdit.section(QLatin1Char('='),0,0),value=m_options.liveEdit.section(QLatin1Char('='),1);
    addStage([this] {
        const auto lease=m_connection.lease();
        return m_connection.ready() && lease.value("holderId").toInt()!=0 && !lease.value("mine").toBool() &&
            (!m_options.kind.layout || !m_options.select || !m_connection.layout().value("selected").toString().isEmpty());
    },[this,key,value] {m_connection.setParamText(key,value);});
    addStage([this] {return !m_connection.liveEdit().isEmpty();});
}
void Screenshots::addSettleStage() {
    addStage([this] {
        if(!m_settled.isValid()) {m_settled.start();}
        return m_settled.elapsed()>=m_options.settle;
    });
}
} // namespace drivelink::gui
