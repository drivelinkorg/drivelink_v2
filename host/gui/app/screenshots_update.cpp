// The stages of the Firmware page's screens: installing a file of this computer and restoring a backup.
#include "file_picker.hpp"
#include "firmware_updater.hpp"
#include "screenshots.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <cstdio>

namespace drivelink::gui {
namespace {
void giveUp(const QString &why) {
    std::fprintf(stderr,"The file can't be used: %s\n",qPrintable(why));QCoreApplication::exit(2);
}
}

// --image as a user chooses it in the shell's picker.
void Screenshots::addPickerStages(std::function<bool()> allowed,std::function<void()> open) {
    auto *picker=m_window.property("fileSelection").value<FilePicker *>();
    addStage(std::move(allowed),std::move(open));
    addStage([picker] {return picker->active() && !picker->loading();},
             [this,picker] {picker->enterPath(QFileInfo(m_options.image).absoluteFilePath());});
    addStage([picker] {return picker->canAccept();},[this,picker] {if(!m_options.kind.picker) {picker->accept();}});
}
void Screenshots::addFirmwareStages() {
    // For the main controller, or for the first aux.
    const auto row=[this]() -> QVariantMap {return m_firmware.files().value(m_options.kind.auxUpdate?1:0).toMap();};
    addStage([] {return true;},[this] {m_firmware.setChannel(QStringLiteral("files"));});
    addPickerStages([this,row] {return !row().isEmpty() && m_connection.handOverBlocked().isEmpty();},[this,row] {
        QMetaObject::invokeMethod(&m_window,"chooseFirmwareFile",Q_ARG(QVariant,row().value("controller")),Q_ARG(QVariant,QVariant::fromValue<QObject *>(nullptr)));
    });
    if(m_options.kind.picker) {return;}
    addStage([row] {return QStringList{"ready","failed"}.contains(row().value("state").toString());},[this,row] {
        if(const auto why=row().value("error").toString()+m_firmware.plan().value("error").toString();!why.isEmpty()) {giveUp(why);return;}
        if(!m_options.kind.installs) {return;}
        m_firmware.setTrusted(true);
        m_firmware.setBackup(false); // it would go to the user's folder
        if(m_options.screen.endsWith("writing")) {m_firmware.setPauseAt(62);}
        if(!m_firmware.blocked().isEmpty()) {giveUp(m_firmware.blocked());return;}
        m_firmware.install();
    });
    if(!m_options.kind.installs) {return;}
    if(m_options.screen.endsWith("writing")) {
        addStage([this] {return m_firmware.job().value("percent").toInt()>=62;});
        return;
    }
    addStage([this] {return !m_firmware.installing();},[this] {
        if(m_firmware.job().value("tone").toString()!="ok") {giveUp(m_firmware.job().value("explanation").toString());}
    });
    addStage([this] {return m_connection.ready() && m_firmware.device().value("state").toString()=="ready";});
}
void Screenshots::addRestoreStages() {
    auto &restore=*m_firmware.restore();
    addPickerStages([&restore] {return restore.blocked().isEmpty();},[this] {
        QMetaObject::invokeMethod(&m_window,"chooseBackup",Q_ARG(QVariant,QVariant::fromValue<QObject *>(nullptr)));
    });
    addStage([&restore] {return restore.view().value("state").toString()=="review";},[&restore] {
        if(const auto problems=restore.view().value("problems").toStringList();!problems.isEmpty()) {giveUp(problems.join(QLatin1Char(' ')));}
    });
}
} // namespace drivelink::gui
