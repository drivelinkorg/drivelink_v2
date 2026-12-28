#pragma once
// `drivelink-gui --out`: brings the shell to the state --screen names, renders it at both
// sizes and in both themes, and disconnects (tests/scenarios.py, tests/remote_scenarios.py).
#include "app_settings.hpp"
#include "connection.hpp"
#include "options.hpp"
#include <QDir>
#include <QElapsedTimer>
#include <QQuickWindow>
#include <QTimer>
#include <functional>
#include <vector>

namespace drivelink::gui {
class Screenshots final : public QObject {
public:
    Screenshots(const Options &options,LocalConnection &connection,AppSettings &settings,QQuickWindow &window);
    // Runs in the event loop, which it ends: 0 when all four images are written, else 2.
    // False when the --out folder can't be made.
    bool start();
private:
    // Each stage polls until its condition holds, then runs its action.
    struct Stage { std::function<bool()> ready; std::function<void()> action; };
    void addStage(std::function<bool()> ready,std::function<void()> action=[] {});
    void poll();
    bool capture();
    void showSettingsCard();
    // Opens a dialog of the shell by its objectName.
    void openDialog(const char *name);
    [[nodiscard]] QObject *layoutDialogs() const;
    [[nodiscard]] bool screen(const char *name) const {return m_options.screen==QLatin1String(name);}

    // screenshots.cpp: the shell, Layout and the remote screens. In the order of the stages.
    void addShellStage();
    [[nodiscard]] bool deviceShown() const;
    void showAgentTab();
    void showScreen();
    void openOnScreen();
    void showMonitorPlots();
    void addAuxPageStage();
    void addAssignStages();
    void openAssign();
    void addLeaseStages();
    void addOutcomeStages();
    void addLayoutStages();
    void addLiveEditStages();
    void addSettleStage();
    // screenshots_update.cpp: firmware and aux updates.
    void addImageStages(std::function<bool()> allowed,std::function<void()> open,const char *review,const std::function<void()> &start);
    void addFirmwareStages();
    void addAuxUpdateStages();
    void addUpdatePhaseStages();
    // screenshots_live.cpp: Monitor, manual command, Tune and plant identification.
    void addCommandStages();
    void addTuneStages();
    void applyTuneSetup();
    void addTuneRunStages();
    void addExtraRunStages(int runs);
    void addIdentifyStages();
    void addMonitorStage();

    const Options &m_options;
    LocalConnection &m_connection;
    AppSettings &m_settings;
    QQuickWindow &m_window;
    QDir m_directory;
    QTimer m_timeout,m_poll;
    QElapsedTimer m_settled;
    std::vector<Stage> m_stages;
    size_t m_stage=0;
    bool m_announced=false,m_mineAnnounced=false,m_captured=false;
};
} // namespace drivelink::gui
