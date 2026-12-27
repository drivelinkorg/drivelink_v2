// The stages of the Monitor, manual command, Tune and plant identification screens.
#include "screenshots.hpp"
#include <QCoreApplication>
#include <cstdio>
#include <memory>

namespace drivelink::gui {
// Manual command: the inputs on the card; with values, ARM, then each
// slider held at its value or latched there, as a drag would.
void Screenshots::addCommandStages() {
    auto &command=m_connection.commandView();
    const bool arms=m_options.armsForCommand();
    addStage([this] {return m_connection.armEnabled() || m_connection.armState()==1;},[this,&command,arms] {
        for(const auto &c:m_options.commanded) {command.add(c.key);if(!c.limit.isEmpty()) {command.setLimitText(c.key,c.limit);}}
        if(arms && m_connection.armState()!=1) {m_connection.arm();}
    });
    if(!arms) {return;}
    addStage([this,&command] {return m_connection.armState()==1 && command.enabled();},[this,&command] {
        for(const auto &c:m_options.commanded) {
            if(!c.value) {continue;}
            command.press(c.key);command.drag(c.key,*c.value);
            if(c.latch) {command.setLatched(c.key,true);command.release(c.key);}
        }
    });
}

// Tune: the controller, its params and the test signal as typed; then,
// armed (a vdev only), one step run per gain value as a user would.
void Screenshots::addTuneStages() {
    auto &tune=m_connection.tuneView();
    const auto runs=int(m_options.runValues().size());
    const bool extraRun=m_options.extraRun();
    addStage([this,&tune] {return m_connection.ready() && !tune.controllers().isEmpty();},[this] {applyTuneSetup();});
    if(runs>0 || extraRun || m_options.identify) {
        addStage([this,&tune] {return !tune.gainBusy() && m_connection.armEnabled();},[this] {m_connection.arm();});
        addStage([this,&tune] {return m_connection.armState()==1 && tune.run().value("canRun").toBool();});
    }
    addTuneRunStages();
    if(extraRun) {addExtraRunStages(runs);}
    // After the runs, if any.
    if(m_options.identify) {addIdentifyStages();}
    // A/B: the oldest and the newest gain set with a run, compared.
    if(screen("tune-ab")) {
        addStage([this,&tune] {return !m_connection.tuneRunning() && tune.runCount()>=2;},[&tune] {
            std::vector<int> ids;
            for(const auto &e:tune.historyList()) {if(!e.runs.empty()) {ids.push_back(e.id);}}
            if(ids.size()>=2) {tune.pickCompare(ids.front());tune.pickCompare(ids.back());}
        });
    }
}
void Screenshots::applyTuneSetup() {
    auto &tune=m_connection.tuneView();
    if(m_options.tune) {tune.selectController(*m_options.tune);}
    for(const auto &entry:m_options.tuneSet.split(',',Qt::SkipEmptyParts)) {
        const auto key=entry.section(QLatin1Char('='),0,0),value=entry.section(QLatin1Char('='),1);
        bool isEnum=false;
        for(const auto &e:tune.enums()) {
            const auto m=e.toMap();
            if(m["key"].toString()==key) {isEnum=true;tune.setEnum(key,int(m["options"].toStringList().indexOf(value)));}
        }
        if(!isEnum) {tune.gainText(key,value);}
    }
    for(const auto &entry:m_options.signal.split(',',Qt::SkipEmptyParts)) {
        const auto field=entry.section(QLatin1Char('='),0,0),value=entry.section(QLatin1Char('='),1);
        if(field=="target") {tune.setTarget(value);}
        else if(field=="waveform") {tune.setWaveform(value.toInt());}
        else {tune.setSignalField(field,value);}
    }
}
void Screenshots::addTuneRunStages() {
    auto &tune=m_connection.tuneView();
    const auto key=m_options.tuneRuns.section(QLatin1Char('='),0,0);
    int count=0;
    for(const auto &value:m_options.runValues()) {
        ++count;
        addStage([this,&tune] {return !m_connection.tuneRunning() && !tune.gainBusy();},[&tune,key,value] {tune.gainText(key,value);});
        addStage([&tune] {return !tune.gainBusy() && tune.run().value("canRun").toBool();},[&tune] {tune.startRun();});
        addStage([this,&tune,count] {return !m_connection.tuneRunning() && tune.runCount()==count;});
    }
}
// One run more, captured while it runs, or cut by DISARM.
void Screenshots::addExtraRunStages(int runs) {
    auto &tune=m_connection.tuneView();
    addStage([&tune] {return tune.run().value("canRun").toBool();},[&tune] {tune.startRun();});
    addStage([&tune] {return tune.phase()==TuneView::Phase::Running && tune.run().value("progress").toDouble()>0.3;},
             [this] {if(screen("tune-disarm")) {m_connection.disarm();}});
    if(screen("tune-disarm")) {
        addStage([this,&tune,runs] {return !m_connection.tuneRunning() && tune.runCount()==runs+1;});
    }
}
// Plant identification: show the tab, tick the confirmation, run the step and
// wait (bounded) for the fit.
void Screenshots::addIdentifyStages() {
    auto &tune=m_connection.tuneView();
    auto &id=tune.identifyView();
    auto started=std::make_shared<QElapsedTimer>();
    addStage([this,&id] {return m_connection.armState()==1 && id.availability().value("available").toBool();},[&id] {
        id.setShown(true);id.setConfirmed(true);
    });
    addStage([&tune,&id] {return !tune.gainBusy() && id.run().value("canRun").toBool();},[&id,started] {id.startStep();started->start();});
    addStage([&id,started] {
        if(started->isValid() && started->elapsed()>20000) {
            std::fprintf(stderr,"The identification step did not finish in 20 s: %s\n",qPrintable(id.run().value("text").toString()));
            QCoreApplication::exit(2);return false;
        }
        return !id.run().value("active").toBool() && id.result().value("available").toBool() && !id.result().value("fitting").toBool();
    },[this,&id] {
        const auto responses=id.result().value("responses").toStringList();
        for(qsizetype i=0;i<responses.size();++i) {
            if(m_options.identifyResponse && responses[i].startsWith(*m_options.identifyResponse)) {id.setResponse(int(i));break;}
        }
    });
}

// Data across most of the window, then (paused) freeze it and place the cursors.
void Screenshots::addMonitorStage() {
    auto filled=std::make_shared<QElapsedTimer>();
    addStage([this,filled] {
        if(m_connection.monitorView().nowUs()<=0) {return false;}
        if(!filled->isValid()) {filled->start();}
        return filled->elapsed()>=qint64(m_options.window)*900;
    },[this] {
        if(screen("monitor-paused")) {m_connection.monitorView().setPaused(true);m_connection.monitorView().setCursors(true);}
    });
}
} // namespace drivelink::gui
