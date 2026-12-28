// The stages of the firmware and aux update screens.
#include "file_picker.hpp"
#include "screenshots.hpp"
#include <QCoreApplication>
#include <QFileInfo>
#include <cstdio>

namespace drivelink::gui {
namespace {
QVariant noLauncher() {return QVariant::fromValue<QObject *>(nullptr);}
}

// --image as a user chooses it: the shell's picker, then the review once the
// file has been read. `start` begins the update from the reviewed image.
void Screenshots::addImageStages(std::function<bool()> allowed,std::function<void()> open,const char *review,const std::function<void()> &start) {
    auto *picker=m_window.property("fileSelection").value<FilePicker *>();
    auto *dialog=m_window.property(review).value<QObject *>();
    addStage(std::move(allowed),std::move(open));
    addStage([picker] {return picker->active() && !picker->loading();},
             [this,picker] {picker->enterPath(QFileInfo(m_options.image).absoluteFilePath());});
    addStage([picker] {return picker->canAccept();},[this,picker] {if(!m_options.kind.picker) {picker->accept();}});
    if(m_options.kind.picker) {return;}
    const auto choice=[dialog] {return dialog->property("choice").toMap();};
    addStage([choice] {return choice().contains("fileName") && !choice().value("reading").toBool();},[this,dialog,choice,start] {
        if(!choice().value("ok").toBool()) {
            std::fprintf(stderr,"The image can't be used: %s\n",qPrintable(choice().value("problem").toString()));QCoreApplication::exit(2);return;
        }
        if(m_options.kind.installs) {dialog->setProperty("choice",QVariantMap());start();}
    });
}
void Screenshots::addFirmwareStages() {
    // The firmware state is read after the link is up.
    addImageStages([this] {return m_connection.firmware().value("known").toBool() && m_connection.updateBlocked().isEmpty();},
        [this] {QMetaObject::invokeMethod(&m_window,"chooseFirmware",Q_ARG(QVariant,noLauncher()));},"otaDialog",[this] {
            if(screen("update-writing")) {m_connection.setOtaPauseAt(62);}
            m_connection.startUpdate(!screen("update-rolledback"));
        });
}
void Screenshots::addAuxUpdateStages() {
    // Ready once the link is up and the update state is read.
    const auto card=[this] {return m_connection.auxControllers();};
    addImageStages([card] {
        const auto rows=card().value("rows").toList();
        return !rows.isEmpty() && card().value("updateBlocked").toString().isEmpty() && rows.first().toMap().value("conditions").toString().isEmpty();
    },[this,card] {
        QMetaObject::invokeMethod(&m_window,"chooseAuxImage",Q_ARG(QVariant,card().value("rows").toList().first().toMap().value("key")),
                                  Q_ARG(QVariant,noLauncher()));
    },"auxUpdateDialog",[this] {
        if(screen("aux-update-writing")) {m_connection.setAuxUpdatePauseAt(40);}
        m_connection.startAuxUpdate(false);
    });
    if(screen("aux-update-writing")) {
        addStage([this] {return m_connection.auxUpdate().value("percent").toInt()>=40;});
    }
    if(screen("aux-update-failed")) {
        addStage([this] {return m_connection.auxUpdate().value("phase").toString()=="failed" &&
                                m_connection.auxUpdate().value("retryBlocked").toString().isEmpty();});
    }
}
// The update screens wait for their phase.
void Screenshots::addUpdatePhaseStages() {
    const auto phase=[this](const char *name) {return [this,name] {return m_connection.ota().value("phase").toString()==QLatin1String(name);};};
    if(screen("update-writing")) {
        addStage([this] {return m_connection.ota().value("percent").toInt()>=62;});
    }
    if(screen("update-confirmed")) {addStage(phase("confirmed"));}
    if(screen("update-rolledback")) {
        addStage(phase("unconfirmed"),[this] {m_connection.rollBackFirmware();});
        addStage(phase("rolledBack"));
    }
}
} // namespace drivelink::gui
