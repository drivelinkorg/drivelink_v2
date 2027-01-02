#pragma once
#include "command_view.hpp"
#include "device_models.hpp"
#include "drive_model.hpp"
#include "file_jobs.hpp"
#include "layout_hardware.hpp"
#include "layout_model.hpp"
#include "live_model.hpp"
#include "models.hpp"
#include "monitor_view.hpp"
#include "ota_model.hpp"
#include "aux_status_model.hpp"
#include "aux_update_model.hpp"
#include "remote_model.hpp"
#include "tune_view.hpp"
#include <drivelink/buffers.hpp>
#include <drivelink/link.hpp>
#include <QElapsedTimer>
#include <QHash>
#include <QThread>
#include <QTimer>
#include <functional>
#include <atomic>
#include <memory>

namespace drivelink::update { struct Link; }
namespace drivelink::gui {
struct GuiDispatch;
struct DeviceRead; // hand_over.hpp
// QML-facing interface; a later agent connection can implement the same surface.
class Connection : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool linked READ linked NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(int loadStep READ loadStep NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool closing READ closing NOTIFY changed)
    Q_PROPERTY(bool linkLost READ linkLost NOTIFY changed)
    Q_PROPERTY(bool reconnecting READ reconnecting NOTIFY changed)
    Q_PROPERTY(bool armEnabled READ armEnabled NOTIFY changed)
    Q_PROPERTY(bool arming READ arming NOTIFY changed)
    Q_PROPERTY(bool controllingMotion READ controllingMotion NOTIFY changed)
    Q_PROPERTY(int armState READ armState NOTIFY changed)
    Q_PROPERTY(bool ackEnabled READ ackEnabled NOTIFY changed)
    Q_PROPERTY(QString ackBlockedReason READ ackBlockedReason NOTIFY changed)
    Q_PROPERTY(bool safeMode READ safeMode NOTIFY changed)
    Q_PROPERTY(bool unsaved READ unsaved NOTIFY changed)
    Q_PROPERTY(bool pendingReboot READ pendingReboot NOTIFY changed)
    Q_PROPERTY(QString deviceName READ deviceName NOTIFY changed)
    Q_PROPERTY(QString deviceId READ deviceId NOTIFY changed)
    Q_PROPERTY(QString endpoint READ endpoint NOTIFY changed)
    Q_PROPERTY(int baud READ baud NOTIFY changed)
    Q_PROPERTY(QString reason READ reason NOTIFY changed)
    Q_PROPERTY(QString armBlockedReason READ armBlockedReason NOTIFY changed)
    Q_PROPERTY(QVariantList armChecks READ armChecks NOTIFY changed)
    Q_PROPERTY(QVariantMap lastError READ lastError NOTIFY changed)
    Q_PROPERTY(QVariantMap mismatch READ mismatch NOTIFY changed)
    Q_PROPERTY(QVariantMap info READ info NOTIFY changed)
    Q_PROPERTY(QVariantList limits READ limits NOTIFY changed)
    Q_PROPERTY(QVariantList cpuLoad READ cpuLoad NOTIFY changed)
    Q_PROPERTY(int activeFaults READ activeFaults NOTIFY changed)
    Q_PROPERTY(int faultHistory READ faultHistory NOTIFY changed)
    Q_PROPERTY(bool configBusy READ configBusy NOTIFY changed)
    Q_PROPERTY(QString configAction READ configAction NOTIFY changed)
    Q_PROPERTY(QVariantMap actionBlocked READ actionBlocked NOTIFY changed)
    Q_PROPERTY(QStringList unsavedChanges READ unsavedChanges NOTIFY changed)
    Q_PROPERTY(QVariantMap rebootNotice READ rebootNotice NOTIFY changed)
    Q_PROPERTY(QVariantList recentDevices READ recentDevices NOTIFY recentDevicesChanged)
    // The firmware update dialog (empty when closed) and the Firmware card.
    Q_PROPERTY(QVariantMap ota READ ota NOTIFY changed)
    Q_PROPERTY(QVariantMap firmware READ firmware NOTIFY changed)
    // The aux controller update dialog (auxUpdateView; empty when closed; also
    // retryBlocked) and the Aux page's card (auxCardView).
    Q_PROPERTY(QVariantMap auxUpdate READ auxUpdate NOTIFY changed)
    Q_PROPERTY(QVariantMap auxControllers READ auxControllers NOTIFY changed)
    // The Aux page's selected node, running or staged: {key, label, typeName,
    // loopName, staged, pending, wiring[], channels (auxChannels), hardware
    // (rows, boards, declared as in `layout`), blocked, paramBlocked}; its
    // params (ParamTable, unfiltered); and its live status (auxStatusView and
    // `note`, why there is none).
    Q_PROPERTY(QVariantMap auxNode READ auxNode NOTIFY changed)
    Q_PROPERTY(QAbstractItemModel* auxParams READ auxParams CONSTANT)
    Q_PROPERTY(QVariantMap auxStatus READ auxStatus NOTIFY liveChanged)
    Q_PROPERTY(QAbstractItemModel* instances READ instances CONSTANT)
    Q_PROPERTY(QAbstractItemModel* loops READ loops CONSTANT)
    Q_PROPERTY(QAbstractItemModel* faults READ faults CONSTANT)
    // Layout: the tree (pending and configured views), the selected node's
    // params, and everything else the page shows (counts, the selected node's
    // header, wiring and source rows, loop members, pending changes, why ops
    // are blocked).
    Q_PROPERTY(QAbstractItemModel* layoutTree READ layoutTree CONSTANT)
    Q_PROPERTY(QAbstractItemModel* params READ params CONSTANT)
    // The Device settings card: the writable system params as ParamTable rows
    // and {total, pending, unsavedCount, unsaved, blocked, paramBlocked,
    // rebootNote, safeMode, savedThenDiscarded, discardAfterSave}.
    Q_PROPERTY(QAbstractItemModel* systemParams READ systemParams CONSTANT)
    Q_PROPERTY(QVariantMap deviceSettings READ deviceSettings NOTIFY changed)
    // Link settings trial (issue 105 step 5b): staged warning, reboot wait
    // countdown, active trial banner with confirm action, and outcomes
    // (confirmed, reverted, not_reachable, deferred, wrong_device, other_link).
    Q_PROPERTY(QVariantMap linkTrial READ linkTrial NOTIFY changed)
    Q_PROPERTY(QVariantMap layout READ layout NOTIFY changed)
    // The selected node's live data (its own signal, about 5 Hz): {note,
    // telemetry, hidden, signals[], statistics{}, sources{key: state}}.
    Q_PROPERTY(QVariantMap live READ live NOTIFY liveChanged)
    // The selected instance's actions (ActionTable roles).
    Q_PROPERTY(QAbstractItemModel* actions READ actions CONSTANT)
    // The same actions' outcomes by item key ({state: running, ok, refused,
    // invalid or uncertain; text; values; blobHex; rebooted}) and the key of
    // the one in flight: custom panels follow their own actions with these.
    Q_PROPERTY(QVariantMap actionResults READ actionResults NOTIFY changed)
    Q_PROPERTY(QString actionRunning READ actionRunning NOTIFY changed)
    // The Monitor page (MonitorView): plots, rates, link budget.
    Q_PROPERTY(QObject* monitor READ monitor CONSTANT)
    // Monitor's Manual command card (CommandView).
    Q_PROPERTY(QObject* command READ command CONSTANT)
    // The Tune page (TuneView): gains, test signal, capture, runs.
    Q_PROPERTY(QObject* tune READ tune CONSTANT)
    // Remote mode (H3b-1): a connection through drivelink-agent.
    Q_PROPERTY(bool remote READ remote NOTIFY changed)
    // {chip (DLLeaseChip.Variant), holderId, holderName, holderKind,
    // holderKindText, mine, requesting, revoked, revokedBy, revokedAt, ros,
    // takeBlocked, releaseBlocked}
    Q_PROPERTY(QVariantMap lease READ lease NOTIFY changed)
    // {address, device, deviceId, deviceName, link, clientId, since,
    // protocol, closing}: the agent and the device as the Hello named them.
    Q_PROPERTY(QVariantMap agent READ agent NOTIFY changed)
    // ClientList rows (remote_model.hpp clientRows), refreshed on lease
    // changes and every 2 s while the Device page is shown.
    Q_PROPERTY(QVariantList clients READ clients NOTIFY changed)
    // The agent's history sent at connect, newest first (historyRows).
    Q_PROPERTY(QVariantList agentHistory READ agentHistory NOTIFY changed)
    // The Agent tab's lobby listing: {state: idle, listing, ok, failed;
    // address; devices (agentDeviceRows); failure (agentFailure)}.
    Q_PROPERTY(QVariantMap agentListing READ agentListing NOTIFY changed)
    // Why the last agent connection failed (agentFailure), empty otherwise.
    Q_PROPERTY(QVariantMap agentFailure READ agentFailure NOTIFY changed)
    // Agents found on the network (H3b-2): {state: off, searching, idle;
    // protocol (this GUI's agent protocol); agents (FoundAgents::rows)}.
    Q_PROPERTY(QVariantMap agentBrowse READ agentBrowse NOTIFY changed)
    Q_PROPERTY(QVariantList recentAgents READ recentAgents NOTIFY recentDevicesChanged)
    // A live param edit held for confirmation while another client holds
    // the lease: {key, what, holder, ros}; empty when none.
    Q_PROPERTY(QVariantMap liveEdit READ liveEdit NOTIFY changed)
public:
    using QObject::QObject;
    virtual bool linked() const=0;
    virtual bool loading() const=0;
    virtual int loadStep() const=0;
    virtual bool ready() const=0;
    virtual bool closing() const=0;
    virtual bool linkLost() const=0;
    virtual bool reconnecting() const=0;
    virtual bool armEnabled() const=0;
    virtual bool arming() const=0;
    virtual bool controllingMotion() const=0;
    virtual int armState() const=0;
    virtual bool ackEnabled() const=0;
    virtual QString ackBlockedReason() const=0;
    virtual bool safeMode() const=0;
    virtual bool unsaved() const=0;
    virtual bool pendingReboot() const=0;
    virtual QString deviceName() const=0;
    virtual QString deviceId() const=0;
    virtual QString endpoint() const=0;
    virtual int baud() const=0;
    virtual QString reason() const=0;
    virtual QString armBlockedReason() const=0;
    // The Shell says while its file picker is open for a firmware or aux image:
    // nothing arms meanwhile (Esc in the picker cancels it, not DISARM).
    Q_INVOKABLE virtual void setImagePickerOpen(bool open)=0;
    virtual QVariantList armChecks() const=0;
    virtual QVariantMap lastError() const=0;
    virtual QVariantMap mismatch() const=0;
    virtual QVariantMap info() const=0;
    virtual QVariantList limits() const=0;
    virtual QVariantList cpuLoad() const=0;
    virtual int activeFaults() const=0;
    virtual int faultHistory() const=0;
    virtual bool configBusy() const=0;
    virtual QString configAction() const=0;
    virtual QVariantMap actionBlocked() const=0;
    virtual QStringList unsavedChanges() const=0;
    virtual QVariantMap rebootNotice() const=0;
    virtual QVariantList recentDevices() const=0;
    virtual QVariantMap ota() const=0;
    virtual QVariantMap firmware() const=0;
    virtual QVariantMap auxUpdate() const=0;
    virtual QVariantMap auxControllers() const=0;
    virtual QVariantMap auxNode() const=0;
    virtual QAbstractItemModel *auxParams()=0;
    virtual QVariantMap auxStatus() const=0;
    virtual QAbstractItemModel *instances()=0;
    virtual QAbstractItemModel *loops()=0;
    virtual QAbstractItemModel *faults()=0;
    virtual QAbstractItemModel *layoutTree()=0;
    virtual QAbstractItemModel *params()=0;
    virtual QAbstractItemModel *systemParams()=0;
    virtual QVariantMap deviceSettings() const=0;
    virtual QVariantMap linkTrial() const=0;
    virtual QVariantMap layout() const=0;
    virtual QVariantMap live() const=0;
    virtual QAbstractItemModel *actions()=0;
    virtual QVariantMap actionResults() const=0;
    virtual QString actionRunning() const=0;
    virtual QObject *monitor()=0;
    virtual QObject *command()=0;
    virtual QObject *tune()=0;
    virtual bool remote() const=0;
    virtual QVariantMap lease() const=0;
    virtual QVariantMap agent() const=0;
    virtual QVariantList clients() const=0;
    virtual QVariantList agentHistory() const=0;
    virtual QVariantMap agentListing() const=0;
    virtual QVariantMap agentFailure() const=0;
    virtual QVariantMap agentBrowse() const=0;
    virtual QVariantList recentAgents() const=0;
    virtual QVariantMap liveEdit() const=0;
    // Remote mode. listAgent opens a lobby and lists the agent's devices
    // (agentListing); connectAgent opens the device connection as an
    // observer. The address is host[:port] (port 47620 by default); the token
    // is stored with the recent agent only when rememberToken.
    Q_INVOKABLE virtual void listAgent(const QString &address,const QString &token)=0;
    // Re-lists the answered list's agent quietly (the Agent tab, every 2 s).
    Q_INVOKABLE virtual void refreshAgentList()=0;
    Q_INVOKABLE virtual void connectAgent(const QString &address,const QString &token,const QString &device,bool rememberToken)=0;
    Q_INVOKABLE virtual void forgetAgent(const QString &address)=0;
    // mDNS browsing while the Agent tab is shown (the tab checks the
    // "Find agents on the network" setting): rounds back off from 1 s to
    // 60 s; browseAgentsNow runs one at once and restarts the back-off. Stop
    // forgets the list. Never blocks the GUI thread.
    Q_INVOKABLE virtual void startAgentBrowse()=0;
    Q_INVOKABLE virtual void stopAgentBrowse()=0;
    Q_INVOKABLE virtual void browseAgentsNow()=0;
    // The lease: Take preempts another holder (the agent disarms the device
    // first); Release disarms. Neither ever arms.
    Q_INVOKABLE virtual void takeLease()=0;
    Q_INVOKABLE virtual void releaseLease()=0;
    Q_INVOKABLE virtual void acknowledgeRevoked()=0;
    Q_INVOKABLE virtual void refreshClients()=0;
    // The held live edit: send it (dontAskAgain: no more questions on this
    // connection), or drop it unsent.
    Q_INVOKABLE virtual void applyLiveEdit(bool dontAskAgain)=0;
    Q_INVOKABLE virtual void cancelLiveEdit()=0;
    // The page the shell shows (device, layout, tune, monitor,
    // auxControllers): the live group is set up only while Layout or the Aux
    // page is shown, for that page's selection.
    Q_INVOKABLE virtual void setPage(const QString &page)=0;
    // An action of the selected instance: arguments as text (one per
    // descriptor argument), a hex blob for blob-in actions. Refused locally
    // when blocked or when the input does not parse (nothing sent); else RUN
    // once. An unanswered one is reported as uncertain and never repeated.
    Q_INVOKABLE virtual void runAction(const QString &itemKey,const QStringList &args,const QString &blobHex)=0;
    // Why runAction would refuse this input now: {problem, field} (field -1:
    // none, -2: the blob); empty problem when it would send.
    Q_INVOKABLE virtual QVariantMap checkAction(const QString &itemKey,const QStringList &args,const QString &blobHex) const=0;
    // Layout. Every mutation is sent once and followed by a configuration
    // refresh; an unanswered one is reported as uncertain, never repeated.
    Q_INVOKABLE virtual void selectNode(const QString &key)=0;
    // filter: 0 All, 1 Changed, 2 Pending; text matches param names.
    Q_INVOKABLE virtual void setParamFilter(int filter,const QString &text)=0;
    // A typed value: parsed with the descriptor, refused locally when it does
    // not parse (nothing sent), else SET once.
    Q_INVOKABLE virtual void setParamText(const QString &itemKey,const QString &text)=0;
    // An enum, bool, wiring or source choice by its value bits.
    Q_INVOKABLE virtual void setParamValue(const QString &itemKey,quint32 bits)=0;
    // Drops a refused or edited row's kept value (Esc, or a new edit).
    Q_INVOKABLE virtual void clearParamEdit(const QString &itemKey)=0;
    // Wiring or source targets for a param: {value, text, detail, enabled, reason}.
    Q_INVOKABLE virtual QVariantList layoutCandidates(const QString &itemKey) const=0;
    // The board of the aux node with this key (0: none), for planning only.
    Q_INVOKABLE virtual void declareAuxBoard(const QString &key,int id)=0;
    // The Aux page's node; Layout's selection stays.
    Q_INVOKABLE virtual void selectAux(const QString &key)=0;
    Q_INVOKABLE virtual void previewHardwareAllocation(const QStringList &fields)=0;
    // The instances with pins for Auto-assign all: {key, label, type, unset, set, blocked}.
    Q_INVOKABLE virtual QVariantList hardwareInstances() const=0;
    // `reassign` also replaces the values these instances already have.
    Q_INVOKABLE virtual void previewHardwareAssignAll(const QStringList &instances,bool reassign)=0;
    Q_INVOKABLE virtual void cancelHardwareAllocation()=0;
    Q_INVOKABLE virtual void stageHardwareAllocation()=0;
    // Module types for Add instance: {type, name, need, loops[], defaultLoop}.
    Q_INVOKABLE virtual QVariantList addInstanceTypes() const=0;
    // The loop type's params for Add loop: {id, name, editor, value, ...}.
    Q_INVOKABLE virtual QVariantList addLoopFields() const=0;
    Q_INVOKABLE virtual void addInstance(int type,const QString &label,int loop)=0;
    // fields: item id (as text) → value text.
    Q_INVOKABLE virtual void addLoop(const QString &label,const QVariantMap &fields)=0;
    Q_INVOKABLE virtual void removeNode(const QString &key)=0;
    Q_INVOKABLE virtual void setNodeLabel(const QString &key,const QString &label)=0;
    Q_INVOKABLE virtual void discardPending()=0;
    Q_INVOKABLE virtual void connectTo(const QString &endpoint,int baud=0,int lastBaud=0)=0;
    Q_INVOKABLE virtual void retry()=0;
    Q_INVOKABLE virtual void disconnectDevice()=0;
    Q_INVOKABLE virtual void confirmLink()=0;
    Q_INVOKABLE virtual void dismissLinkOutcome()=0;
    Q_INVOKABLE virtual void arm()=0;
    Q_INVOKABLE virtual void disarm()=0;
    Q_INVOKABLE virtual void acknowledge()=0;
    Q_INVOKABLE virtual void readSystemDiagnostics() {}
    Q_INVOKABLE virtual void rename(const QString &name)=0;
    Q_INVOKABLE virtual void save()=0;
    Q_INVOKABLE virtual void revert()=0;
    Q_INVOKABLE virtual void reboot()=0;
    Q_INVOKABLE virtual void saveAndReboot()=0;
    Q_INVOKABLE virtual void factoryReset()=0;
    Q_INVOKABLE virtual void exitSafeMode()=0;
    Q_INVOKABLE virtual void dismissRebootNotice()=0;
    Q_INVOKABLE virtual QVariantList serialPorts()=0;
    Q_INVOKABLE virtual void forgetRecent(const QString &id)=0;
    // Firmware update (OTA). inspectImage takes a path or a file:// URL and
    // returns {fileName, reading: true} while a job reads the file; then
    // imageInspected() brings {ok: false, problem} or the image's description,
    // and that image becomes the one startUpdate writes. A result with `ok` or
    // `problem` is final and has no signal. The device, its arm state and the
    // target are checked again when the file has been read
    // (gui_file_picker/D-13). The update runs once: REBOOT is never repeated, and
    // CONFIRM follows only the full identity check (never with confirm=false).
    Q_INVOKABLE virtual QVariantMap inspectImage(const QString &fileOrUrl)=0;
    Q_INVOKABLE virtual void startUpdate(bool confirm=true)=0;
    Q_INVOKABLE virtual void abortUpdate()=0;
    Q_INVOKABLE virtual void closeUpdate()=0;
    // Explicit user actions on the running/prepared image (Firmware card and
    // the dialog's unconfirmed state). Each request is sent once.
    Q_INVOKABLE virtual void confirmFirmware()=0;
    Q_INVOKABLE virtual void rollBackFirmware()=0;
    Q_INVOKABLE virtual void abortPreparedUpdate()=0;
    // Aux controller update. inspectAuxImage takes the aux's row key as well and
    // works the same: auxImageInspected() brings auxImageView, or {ok: false,
    // problem}, and startAuxUpdate writes that image to that aux. An unfinished
    // update on the device goes on only with its own image.
    Q_INVOKABLE virtual QVariantMap inspectAuxImage(const QString &key,const QString &fileOrUrl)=0;
    // Drops the image being read, of either kind: nothing more comes from it.
    // One image is read at a time, so a new inspection does this too.
    Q_INVOKABLE virtual void cancelInspection()=0;
    Q_INVOKABLE virtual void startAuxUpdate(bool allowMismatch=false)=0;
    Q_INVOKABLE virtual void abortAuxUpdate()=0;
    Q_INVOKABLE virtual void closeAuxUpdate()=0;
    // The ended update again, with the same image.
    Q_INVOKABLE virtual void retryAuxUpdate()=0;
    // ABORTs the unfinished update another host left on the device.
    Q_INVOKABLE virtual void discardAuxUpdate()=0;
    Q_INVOKABLE void copyToClipboard(const QString &text) const;
    // A custom panel's small UTF-8 text files (calibration files): a path or
    // a file:// URL, at most kPanelFileBytes. Off the GUI thread
    // (gui_file_picker/D-8): the returned job number comes back once with
    // textFileFinished(), a refusal too, unless it was cancelled. `target`: the
    // destination the picker checked. A cancelled write may still land.
    static constexpr qint64 kPanelFileBytes=qint64{64}*1024;
    Q_INVOKABLE int readTextFile(const QString &fileOrUrl);
    Q_INVOKABLE int writeTextFile(const QString &fileOrUrl,const QString &text,const QVariant &target={});
    Q_INVOKABLE void cancelTextFile(int job);
    FileJobs &panelFiles() {return m_files;}
    // Empty when the device would accept the name (SET_NAME rules).
    Q_INVOKABLE QString nameProblem(const QString &name) const;
signals:
    void changed();
    // {ok, text (of a read), path} or {ok: false, error, path}.
    void textFileFinished(int job,QVariantMap result);
    void imageInspected(QVariantMap image);
    void auxImageInspected(QVariantMap image);
    void systemDiagnosticsRead(QVariantList tasks, QString crash);
    void notification(QString text,int tone);
    void disconnected();
    // The device refused ARM; the shell shows the refusal under the Arm button.
    void armRefused(QString reason);
    // Separate from changed(): the list only changes on connect/rename/forget.
    void recentDevicesChanged();
    // A layout op finished (op: addInstance, addLoop, remove, label, discard).
    // Dialogs show a refusal next to their button and close on success.
    void layoutResult(QString op,bool ok,QString message);
    void liveChanged();
    // This window lost the lease to another client's Take (the agent
    // disarmed the device): by is the new holder's name when known.
    void leaseRevoked(QString by);
private:
    int startTextFile(FileJobs::Kind kind,const QString &path,QString refusal,
                      std::function<QVariantMap(const picker::Stopped &)> work);
    QHash<int,QString> m_textFiles; // unfinished job -> its path
    int m_lastTextFile=0;
    FileJobs m_files; // last: its results use the members above
};

class LocalConnection final : public Connection {
    Q_OBJECT
    Q_PROPERTY(bool handingOver READ handingOver NOTIFY changed)
public:
    explicit LocalConnection(QObject *parent=nullptr);
    ~LocalConnection() override;
    bool linked() const override;
    bool loading() const override { return m_loading; }
    int loadStep() const override { return m_loadStep; }
    bool ready() const override;
    bool closing() const override {return m_closing;}
    bool linkLost() const override {return m_linkLost;}
    bool reconnecting() const override {return m_reconnecting;}
    bool armEnabled() const override;
    bool arming() const override {return m_arming;}
    bool controllingMotion() const override;
    int armState() const override;
    bool ackEnabled() const override;
    QString ackBlockedReason() const override;
    bool safeMode() const override;
    bool unsaved() const override;
    bool pendingReboot() const override;
    QString deviceName() const override;
    QString deviceId() const override;
    QString endpoint() const override {return m_endpoint;}
    int baud() const override {return m_baud;}
    QString reason() const override;
    QString armBlockedReason() const override;
    void setImagePickerOpen(bool open) override;
    QVariantList armChecks() const override;
    QVariantMap lastError() const override {return m_error;}
    QVariantMap mismatch() const override {return m_mismatch;}
    QVariantMap info() const override;
    QVariantList limits() const override;
    QVariantList cpuLoad() const override;
    int activeFaults() const override;
    int faultHistory() const override;
    bool configBusy() const override {return !m_configAction.isEmpty();}
    QString configAction() const override {return m_configAction;}
    QVariantMap actionBlocked() const override;
    QStringList unsavedChanges() const override;
    QVariantMap rebootNotice() const override {return m_notice;}
    QVariantList recentDevices() const override {return m_recent.list();}
    QVariantMap ota() const override;
    QVariantMap firmware() const override;
    QVariantMap auxUpdate() const override;
    QVariantMap auxControllers() const override;
    QVariantMap auxNode() const override;
    QAbstractItemModel *auxParams() override {return &m_auxParams;}
    QVariantMap auxStatus() const override;
    QAbstractItemModel *instances() override {return &m_instances;}
    QAbstractItemModel *loops() override {return &m_loops;}
    QAbstractItemModel *faults() override {return &m_faults;}
    QAbstractItemModel *layoutTree() override {return &m_layoutTree;}
    QAbstractItemModel *params() override {return &m_params;}
    QAbstractItemModel *systemParams() override {return &m_systemParams;}
    QVariantMap deviceSettings() const override;
    QVariantMap linkTrial() const override;
    QVariantMap layout() const override;
    QVariantMap live() const override;
    QAbstractItemModel *actions() override {return &m_actions;}
    QObject *monitor() override {return &m_monitor;}
    MonitorView &monitorView() {return m_monitor;}
    QObject *command() override {return &m_command;}
    CommandView &commandView() {return m_command;}
    QObject *tune() override {return &m_tune;}
    TuneView &tuneView() {return m_tune;}
    bool remote() const override {return m_agent.has_value();}
    QVariantMap lease() const override;
    QVariantMap agent() const override;
    QVariantList clients() const override {return m_clients;}
    QVariantList agentHistory() const override {return m_agentHistory;}
    QVariantMap agentListing() const override {return m_listing;}
    QVariantMap agentFailure() const override {return m_agentFailure;}
    QVariantMap agentBrowse() const override;
    QVariantList recentAgents() const override {return m_recentAgents.list();}
    QVariantMap liveEdit() const override;
    void listAgent(const QString &address,const QString &token) override;
    void refreshAgentList() override;
    void connectAgent(const QString &address,const QString &token,const QString &device,bool rememberToken) override;
    void forgetAgent(const QString &address) override;
    void startAgentBrowse() override;
    void stopAgentBrowse() override;
    void browseAgentsNow() override;
    void takeLease() override;
    void releaseLease() override;
    void acknowledgeRevoked() override;
    void refreshClients() override;
    void applyLiveEdit(bool dontAskAgain) override;
    void cancelLiveEdit() override;
    const LeaseTracker &leaseTracker() const {return m_lease;}
    // The client name this window sends in its Hello (tests set their own).
    void setClientName(const QString &name) {m_clientName=name;}
    // Why exclusive operations are refused now (the agent's lease rule);
    // empty on a direct connection.
    QString exclusiveBlocked() const;
    // Why a Tune run cannot start now (empty when it can).
    QString tuneBlocked() const;
    bool tuneRunning() const {return m_tuneRun.has_value();}
    // Why manual commands are not accepted now (empty when they are).
    QString commandBlocked() const;
    // The command groups this connection configured: {id, loop, refs, values} (tests).
    std::vector<CommandPlan> commandGroups() const;
    void setPage(const QString &page) override;
    // Monitor's subscription groups, one per plotted loop (tests).
    std::vector<uint8_t> monitorSubscriptions() const;
    const ActionTable &actionTable() const {return m_actions;}
    QVariantMap actionResults() const override;
    QString actionRunning() const override {return m_actionRunning;}
    void runAction(const QString &itemKey,const QStringList &args,const QString &blobHex) override;
    QVariantMap checkAction(const QString &itemKey,const QStringList &args,const QString &blobHex) const override;
    // The live group of the shown page's node, when this GUI configured one (tests).
    std::optional<uint8_t> liveSubscription() const {return m_live?std::optional<uint8_t>(m_live->id):std::nullopt;}
    // Where custom panels are looked up: <root>/<type name>/Panel.qml. The
    // default is the compiled-in DriveLink.Modules resources; tests point it
    // at a directory.
    void setPanelRoot(const QString &root) {m_panelRoot=root;emit changed();}
    void selectNode(const QString &key) override;
    void setParamFilter(int filter,const QString &text) override;
    void setParamText(const QString &itemKey,const QString &text) override;
    void setParamValue(const QString &itemKey,quint32 bits) override;
    void clearParamEdit(const QString &itemKey) override;
    QVariantList layoutCandidates(const QString &itemKey) const override;
    void declareAuxBoard(const QString &key,int id) override;
    void selectAux(const QString &key) override;
    void previewHardwareAllocation(const QStringList &fields) override;
    QVariantList hardwareInstances() const override;
    void previewHardwareAssignAll(const QStringList &instances,bool reassign) override;
    void cancelHardwareAllocation() override;
    void stageHardwareAllocation() override;
    QVariantList addInstanceTypes() const override;
    QVariantList addLoopFields() const override;
    void addInstance(int type,const QString &label,int loop) override;
    void addLoop(const QString &label,const QVariantMap &fields) override;
    void removeNode(const QString &key) override;
    void setNodeLabel(const QString &key,const QString &label) override;
    void discardPending() override;
    // Why layout ops (add, remove, label, discard, reboot params) are refused
    // now; empty when they are allowed.
    QString layoutBlocked() const;
    // Layout ops and reboot params also follow the agent's lease rule; live
    // params only the common blocks (and a reboot in progress). One place for
    // the Layout page and the Device settings card.
    QString rebootBlocked() const;
    QString liveParamBlocked() const;
    QString selectedNode() const {return m_selected;}
    void connectTo(const QString &,int baud=0,int lastBaud=0) override;
    void retry() override;
    void disconnectDevice() override;
    void confirmLink() override;
    void dismissLinkOutcome() override;
    void arm() override;
    void disarm() override;
    void acknowledge() override;
    void readSystemDiagnostics() override;
    void rename(const QString &) override;
    void save() override;
    void revert() override;
    void reboot() override;
    void saveAndReboot() override;
    void factoryReset() override;
    void exitSafeMode() override;
    void dismissRebootNotice() override;
    QVariantList serialPorts() override;
    void forgetRecent(const QString &id) override;
    QVariantMap inspectImage(const QString &fileOrUrl) override;
    void startUpdate(bool confirm=true) override;
    void abortUpdate() override;
    void closeUpdate() override;
    void confirmFirmware() override;
    void rollBackFirmware() override;
    void abortPreparedUpdate() override;
    QVariantMap inspectAuxImage(const QString &key,const QString &fileOrUrl) override;
    void cancelInspection() override;
    FileJobs &imageFiles() {return m_imageFiles;}
    void startAuxUpdate(bool allowMismatch=false) override;
    void abortAuxUpdate() override;
    void closeAuxUpdate() override;
    void retryAuxUpdate() override;
    void discardAuxUpdate() override;
    std::optional<AuxUpdateStatus> auxUpdateStatus() const {return m_auxStatus;}
    // Tests and screenshots: hold an aux update once it has written `percent`.
    void setAuxUpdatePauseAt(int percent) {m_auxPause->store(percent);}
    // Why an update cannot start now (empty when it can).
    QString updateBlocked() const;
    // This window's link for an installation of the Firmware page (connection_handover.cpp, distribution/D-DU9a-3).
    // It also serves the refused device of an older version (mismatch() with `updatable`), which has no connection.
    bool olderDevice() const;
    QString handOverBlocked() const; // why none can start now; empty when one can
    // From here on nothing arms, and the configuration stays as it is. False when it is blocked.
    bool prepareHandOver();
    // Closes the connection; handedOver() follows. False, and nothing is prepared any more, when it is blocked by now.
    bool handOver();
    bool handingOver() const {return m_handOver!=HandOver::None;}
    // What the Device page tells as the last update of this device.
    void noteUpdate(const QString &id,const QString &before,const QString &version,bool wentBack);
    update::Link handOverLink() const;
    // Ends it from any state. `connect` opens a link that was given away again, for as long as a reboot may take.
    void takeBack(bool connect);
    // The device and its auxes as host/update sees them. False, without a call of `done`, when they can't be read now.
    bool readForUpdate(std::function<void(DeviceRead)> done);
    // Another number for each connection.
    uint64_t connectionSerial() const {return m_connectionSerial;}
    std::optional<OtaStatus> otaStatus() const {return m_otaStatus;}
    // Tests and screenshots: hold the upload once it reaches `percent`
    // (-1 releases). Abort and close still end a held upload.
    void setOtaPauseAt(int percent) {m_otaPause->store(percent);}
    // Tests and screenshots keep their recent devices apart from the user's.
    QString settingsPath() const {return m_recent.path();}
    void setSettingsPath(const QString &path) {
        m_recent=RecentDevices(path);m_recentAgents=RecentAgents(m_recent.path());
        m_command.setSettingsPath(m_recent.path());emit recentDevicesChanged();
    }
    // The reconnect window after a requested reboot (default 30 s). The reboot of an
    // update adds the device's otaInstallAllowance().
    void setReconnectWindow(int ms) {m_reconnectWindowMs=ms;}
    // Test override for the link-trial reconnect window (0 = use expectation window).
    void setLinkWaitWindow(int ms) {m_linkWaitOverrideMs=ms;}
    std::shared_ptr<const DeviceSnapshot> snapshot() const {return m_snapshot;}
    // Tests/next screens can select descriptor rows without adding module rules.
    void selectRows(DescriptorRows &,uint8_t type,uint8_t instance,bool pending=false) const;
    // Groups this connection configured on the device, for tests.
    std::vector<uint8_t> ownedSubscriptions() const;
    // Tests and the bench check: run a device operation on this connection's
    // service executor; `done` receives the error text (empty on success) on
    // the GUI thread. Returns false without a session.
    bool runOnDevice(std::function<void(Client &)> operation,std::function<void(QString)> done);
    // The state the service executor shares with this window (defined in
    // connection_internal.hpp); tests drive its subscription-slot rules.
    struct Context;
signals:
    void handedOver(); // the port is free
private:
    enum class HandOver {None,Preparing,Leaving,Gone};
    HandOver m_handOver=HandOver::None;
    void linkIsFree();
    // Remote mode (connection_remote.cpp).
    struct AgentTarget {QString address,endpoint,token,device;bool rememberToken=true;};
    std::optional<AgentTarget> m_agent; // set for a remote connection, kept for Retry
    std::optional<AgentTarget> m_handOverAgent;
    LeaseTracker m_lease;
    drivelink::agent::DeviceRecord m_agentRecord;
    QDateTime m_agentSince;
    QString m_clientName,m_agentClosing;
    QVariantList m_clients,m_agentHistory;
    std::vector<drivelink::agent::HistoryEntry> m_historyEntries;
    QVariantMap m_listing,m_agentFailure;
    RecentAgents m_recentAgents;
    std::unique_ptr<QThread> m_lister;
    uint64_t m_listSerial=0;
    bool m_listBusy=false,m_listQueued=false; // a lister thread runs / an explicit list waits for it
    std::pair<QString,QString> m_listTarget; // address, token of the last list
    void startList(bool quiet);
    // mDNS browse (connection_remote.cpp): one round at a time on m_browser.
    std::unique_ptr<QThread> m_browser;
    std::shared_ptr<std::atomic<bool>> m_browserDone; // m_browser's round ended
    QTimer m_browseTimer;
    FoundAgents m_found;
    uint64_t m_browseSerial=0;
    unsigned m_browseRounds=0;
    bool m_browseOn=false,m_browseBusy=false,m_browseNow=false;
    std::optional<std::vector<discovery::FoundAgent>> m_fakeAgents; // DRIVELINK_GUI_FAKE_AGENTS
    void browseRound();
    QDateTime m_revokedAt;
    bool m_leasePending=false,m_clientsPending=false,m_historyDone=false;
    uint64_t m_liveEditSerial=0;
    bool m_clientsAgain=false; // a Lease event came while a ClientList read was out
    int m_clientsTick=0;
    struct LiveEditHold {QString key,what;std::function<void()> send,cancel;};
    std::optional<LiveEditHold> m_liveEdit;
    bool m_liveEditOptOut=false;
    QString m_consentKey;
    QElapsedTimer m_consentSeen;
    // A live param edit while another client holds the lease waits for the
    // operator (G6); true when it was held.
    bool holdLiveEdit(const QString &key,const QString &what,std::function<void()> send,std::function<void()> cancel);
    void dropLiveEdit();
    // connection_open.cpp
    struct Opener;
    void open(const QString &endpoint,int baud,int lastBaud=0);
    void chooseBaud(int baud,int lastBaud);
    void resetForOpen();
    void pollAgentEvents();
    void agentEvent(const Frame &frame);
    void leaseGained();
    void leaseLost(bool revoked);
    void rebuildHistory();
    enum class Op {Rename,Save,Revert,Reboot,SaveAndReboot,FactoryReset,ExitSafeMode};
    // Firmware update state (connection_ota.cpp).
    std::optional<OtaJob> m_ota;
    std::shared_ptr<const OtaImage> m_chosenImage;
    QString m_chosenFile;
    std::optional<OtaStatus> m_otaStatus;
    uint64_t m_otaStatusSerial=0,m_otaStatusGeneration=0,m_otaRun=0,m_connectionSerial=0;
    uint64_t m_otaRebootSerial=0,m_otaRebootGeneration=0;
    bool m_otaStatusPending=false,m_otaStatusFailed=false;
    bool m_imagePickerOpen=false;
    // Reads an image in a job (connection_internal.hpp). On the GUI thread
    // `blocked` then says why it can't be used now; otherwise `accept` describes
    // it and keeps it when it is ok. `finished` brings the result.
    template<class Image> QVariantMap readImage(const QString &fileOrUrl,Image (*load)(const std::string &),
        std::function<QString()> blocked,std::function<QVariantMap(std::shared_ptr<const Image>,const QString &path)> accept,
        void (Connection::*finished)(QVariantMap));
    uint64_t m_inspection=0; // the read in flight; a result of another one is dropped
    QString m_inspectionPath;
    std::shared_ptr<std::atomic<bool>> m_otaCancel=std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<int>> m_otaPause=std::make_shared<std::atomic<int>>(-1);
    // Candidates this GUI uploaded, per device id, for confirmation with the
    // identity check after the dialog was closed.
    QHash<QString,OtaCandidate> m_candidates;
    void readOtaStatus();
    void otaReboot();
    void otaRefresh();
    void otaConfirm(bool explicitRequest);
    void otaStop(OtaJob::Phase phase,const QString &message);
    void otaInterrupted(const QString &why);
    QString firmwareActionBlocked() const;
    // Why an operation that needs the device for itself is refused now, given
    // the caller's common block (an update of either kind).
    QString soleUseBlocked(const QString &common) const;
    // Aux controller update (connection_aux_update.cpp).
    std::optional<AuxUpdateJob> m_auxJob;
    std::shared_ptr<const AuxImage> m_auxImage;
    QString m_auxFile;
    InstanceKey m_auxNode{};
    // The device's last update, per connection and boot; none until it is read.
    std::optional<AuxUpdateStatus> m_auxStatus;
    uint64_t m_auxStatusSerial=0,m_auxStatusGeneration=0,m_auxRun=0;
    bool m_auxStatusPending=false,m_auxStatusFailed=false;
    // An ABORT was sent: STATUS stays active until the loop lets go.
    QElapsedTimer m_auxAborting;
    std::shared_ptr<std::atomic<bool>> m_auxCancel=std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<int>> m_auxPause=std::make_shared<std::atomic<int>>(-1);
    // The running aux nodes; with `staged`, every one the Aux page lists.
    std::vector<InstanceKey> auxNodeKeys(bool staged=false) const;
    // The Aux page's selected node (connection_aux_page.cpp).
    QString m_auxSelected;
    ParamTable m_auxParams;
    QVariantMap m_auxHardware;
    void updateAuxSelection();
    void readAuxStatus();
    void auxRefresh();
    void pollAuxStatus();
    void auxInterrupted(const QString &why);
    void runAuxUpdate(AuxUpdateJob job);
    bool auxJobActive() const {return m_auxJob && m_auxJob->active();}
    // An active update this window doesn't run.
    bool auxUnfinished() const;
    // Why an active aux update, ours or not, blocks everything else.
    QString auxHold() const;
    QString auxActionBlocked() const;
    // Why an update of `node` with this image can't start; no image: with any.
    QString auxUpdateBlocked(InstanceKey node,const AuxImage *image) const;
    // commonBlock() without the aux update.
    QString deviceBusy() const;
    // Confirm and Roll back: reports why not and returns false when no
    // unconfirmed build may be chosen now; false without a report while an
    // update is active.
    bool unconfirmedBuildChoice();
    // Layout (connection_layout.cpp).
    LayoutTree m_layoutTree;
    ParamTable m_params,m_systemParams;
    QString m_selected,m_paramFilterText;
    int m_paramFilter=0;
    bool m_paramsArmed=false,m_layoutReady=false,m_paramsSafe=false,m_paramsReboot=false,m_savedPending=false;
    AuxDeclarations m_auxDeclarations;
    QVariantMap m_hardware;
    std::optional<HardwareProposal> m_hardwareProposal;
    quint64 m_hardwareRequest=0;
    bool m_hardwarePlanning=false;
    // Moves when the layout, the diagnostics or a declared board may have changed.
    int m_hardwareRevision=0;
    void updateHardware();
    // The planner's choices and drive details for one node: {rows, fields, blocked,
    // driveNotice, boards, auxKey, auxLabel, declared}, and how its table shows the drives.
    QVariantMap hardwareView(const QString &key,DriveView &drives) const;
    DriveView m_drives,m_auxDrives;
    BusClocks m_busClocks;
    void planHardware(HardwareRequest request,std::optional<InstanceKey> selection);
    // Per item key: sending, applied, clamped, rejected, uncertain.
    QHash<QString,ParamEdit> m_edits;
    // Params this GUI changed since the last SAVE, per device id.
    QHash<QString,QSet<QString>> m_changedParams;
    // Drops kept refusals of nodes neither page shows.
    void dropHiddenEdits();
    // Drops the action outcomes of a node or boot that is gone; the one in flight keeps its row.
    void dropActionOutcomes();
    // The wiring and source rows of a node ({wiring, sources}), locked by `blocked`.
    std::pair<QVariantList,QVariantList> targetRows(InstanceKey node,const QString &blocked) const;
    void rebuildLayout(bool metadata);
    void updateParams();
    // The Param item a QML key names while the device is ready, with its ref; null otherwise.
    const ModelItem *paramAt(const QString &itemKey,Ref &ref) const;
    void sendParam(const Ref &,uint32_t bits,const QString &text);
    struct ParamWrite;
    QString paramBlocked(const Ref &,const ItemDescriptor &,bool staged,const QString &key) const;
    void paramReplied(const ParamWrite &write,const std::expected<ParamResult,Error> &result);
    void paramApplied(const ParamWrite &write,uint32_t applied,bool pendingReboot);
    void refreshConfig();
    // `failed` can add to the message of a refused or uncertain op.
    void runLayoutOp(const QString &op,std::function<int(Client &)> work,std::function<QString(int)> done,
                     std::optional<InstanceKey> removed={},std::function<QString(QString)> failed={});
    // Staged (pending) changes this GUI made, per device id: their lines in
    // m_changes go when Discard all drops them.
    QHash<QString,QStringList> m_stagedLines;
    void noteStaged(const QString &id,const QString &line) {m_changes[id]<<line;m_stagedLines[id]<<line;}
    void forgetChanges(const QString &id) {
        m_changes.remove(id);m_changedParams.remove(id);m_stagedLines.remove(id);
        m_tuneLines.removeIf([&](QHash<QString,TuneLine>::iterator it) {return it.key().startsWith(id+"/");});
    }
    // Live data of the shown page's node (connection_live.cpp): one GUI-owned
    // subscription group, reconfigured or cleared as the selection changes;
    // one mutation at a time, the latest selection wins.
    struct LiveGroup {
        QString key;LivePlan plan;uint64_t generation=0;uint8_t id=0;
        std::shared_ptr<GroupBuffer> buffer;
    };
    std::optional<LiveGroup> m_live;
    LiveValues m_liveValues;
    std::optional<uint16_t> m_liveCounter;
    QElapsedTimer m_liveSeen;
    QString m_liveAttempt,m_liveNote,m_panelRoot=QStringLiteral(":/qt/qml/DriveLink/Modules");
    bool m_livePending=false;
    // Actions: the one in flight and each row's last outcome (state: running,
    // ok, refused, invalid, uncertain).
    QString m_actionRunning;
    QHash<QString,QVariantMap> m_actionResults;
    ActionTable m_actions;
    void updateActions();
    // Monitor (connection_monitor.cpp): one group per plotted loop, set up
    // after the live group; one mutation at a time across both.
    struct MonitorGroup {
        MonitorPlan plan;uint64_t generation=0;uint8_t id=0;
        std::shared_ptr<GroupBuffer> buffer;
        std::optional<uint16_t> counter;
    };
    MonitorView m_monitor;
    std::vector<MonitorGroup> m_monitorGroups;
    // The page the shell shows; until it reports one (tests), Layout.
    QString m_monitorAttempt,m_page=QStringLiteral("layout");
    bool m_monitorPending=false,m_monitorListStale=true;
    int m_monitorRetries=0;
    QTimer m_monitorTimer;
    struct MonitorSetup;
    struct MonitorPass;
    void syncMonitor();
    void monitorSetupFailed(const std::shared_ptr<Context> &c,const Error &error);
    void applyMonitorSetup(const MonitorSetup &setup);
    void showLinkUse(const GroupList &list);
    void pollMonitor();
    void resetMonitorGroups();
    // Manual command (H2d-2): the card, its value groups after setup, and
    // the discard before a live param write to a commanded instance.
    CommandView m_command;
    void configureCommands();
    void discardCommands(uint8_t type,uint8_t instance);
    // Takes an instance this GUI commands off manual command (hold rule): its
    // queued values are discarded and its group sends 0 for it until
    // m_command.endWrite. False, doing nothing, when it is not commanded.
    bool holdCommands(uint8_t type,uint8_t instance);
    // This window's accepted ARM (m_armEpoch), 0 while it is not armed by it.
    uint64_t ownArmEpoch() const {return m_ownArm && armState()==1?m_armEpoch:0;}
    // Tune (connection_tune.cpp): live gain writes and one run at a time.
    struct TuneRun {
        TuneView::RunSetup setup;
        uint64_t generation=0;
        uint64_t serial=0; // this run among all of this connection (a late reply of an earlier run is ignored)
        uint8_t loop=0;
        std::optional<uint32_t> run;
        bool holding=false,signalEnded=false,stopRequested=false,cancelRequested=false,polling=false,reading=false;
        RunEnd end=RunEnd::Completed;
        std::optional<int64_t> endedUs;
        std::optional<CaptureData> data;
        bool quietHold=false; // a cancel: its own toast says so
        QElapsedTimer elapsed;
        QElapsedTimer paramsWait;
        bool paramsReady=false;
        // H2e-3: plant identification's step (its mode written for it).
        std::optional<IdentifyView::Setup> identify;
        bool modeWritten=false; // the mode write may have landed: write the previous value back
        bool restoreQueued=false;
        uint64_t armEpoch=0;    // the ARM the step was started under
    };
    // H2e-3: the mode to write back once the step's signal has stopped.
    struct ModeRestore {
        Ref ref{};
        uint32_t value=0;
        QString text; // "mode: velocity"
        uint64_t generation=0;
        bool holding=false; // the controller's hold moved here from the run or its release
        bool sending=false;
    };
    struct TuneLine {QString line,before;};
    // A run given up while its signal may still run: the controller's manual
    // commands stay at 0 until STATUS shows the signal stopped (a zero frame
    // sent before STOP lands is discarded by the generator).
    struct TuneRelease {
        std::optional<InstanceKey> key; // none: nothing of ours is held
        uint64_t generation=0;
        uint8_t loop=0;
        std::optional<uint32_t> run;
        bool polling=false;
    };
    // How a run ends: DeviceGone (Boot, close) sends nothing to the device.
    enum class TuneEnd {Done, AbortCapture, DeviceGone};
    TuneView m_tune;
    std::optional<TuneRun> m_tuneRun;
    uint64_t m_tuneSerial=0;
    std::optional<TuneRelease> m_tuneRelease;
    std::optional<ModeRestore> m_modeRestore;
    QTimer m_tuneTimer,m_tuneRefresh;
    // Per device id and item key: the change line a Tune write added last.
    QHash<QString,TuneLine> m_tuneLines;
    void setupTune();
    void syncTune();
    void tuneWrite(std::vector<Ref> refs,const std::vector<uint32_t> &bits,std::function<void(QString)> done);
    // `uncertain`: no reply in time; the device may have applied it.
    void tuneWriteEx(std::vector<Ref> refs,const std::vector<uint32_t> &bits,std::function<void(QString,bool uncertain)> done);
    void startTuneRun();
    // H2e-3: the identification step (the mode switched for it), the chain
    // both share, the phase of whichever runs, and the mode written back.
    void startIdentify();
    void identifySwitchMode();
    void startTuneChain();
    void waitForTuneParams(Ref ref);
    void runPhase(TuneView::Phase,const QString &text={},double progress=-1);
    QString runLabel() const;
    void queueModeRestore();
    void restoreMode();
    void endIdentify();
    void dropModeRestore();
    void stopTuneRun();
    // H2e-2: a gain changed during a run with Auto re-run on: STOP, ABORT, not kept.
    void cancelTuneRun();
    void tuneSignalEnded(TestgenReason reason,std::optional<uint32_t> elapsedMs);
    void pollTune();
    void readTuneCapture();
    void finishTuneRun();
    void endTuneRun(const QString &failure,TuneEnd how=TuneEnd::Done,int tone=2);
    void holdUntilStopped(bool quiet=false);
    void pollTuneRelease();
    void syncLive();
    // The node the shown page reads live; empty on a page without one.
    QString liveNode() const;
    // The live group and its sample while they are this node's, else null.
    std::pair<const LivePlan *,const LiveValues *> liveOf(const QString &key) const;
    // Why this node has no live values now (empty when it has).
    QString liveNoteOf(const QString &key,InstanceKey node) const;
    bool subsMutable() const;
    void pollLive();
    void resetLive();
    QString actionCommon() const;
    std::shared_ptr<Context> m_context;
    std::unique_ptr<QThread> m_opener;
    std::shared_ptr<GuiDispatch> m_dispatch;
    std::shared_ptr<const DeviceSnapshot> m_snapshot;
    InstanceTree m_instances;
    LoopTable m_loops;
    FaultList m_faults;
    RecentDevices m_recent;
    QTimer m_timer;
    QElapsedTimer m_seen,m_closeElapsed,m_lossElapsed,m_reconnectElapsed;
    QString m_endpoint,m_blocked,m_configAction,m_subsNote,m_recordedName;
    QVariantMap m_error,m_mismatch,m_notice;
    // Changes this GUI made since the last SAVE, per device id.
    QHash<QString,QStringList> m_changes;
    int m_baud=921600,m_requestedBaud=0,m_lastBaud=0,m_loadStep=0,m_reconnectWindowMs=30000,m_pollTick=0;
    // Link settings trial state (issue 105 step 5b).
    std::optional<LinkExpectation> m_linkExpectation;
    QVariantMap m_linkOutcome;
    QElapsedTimer m_linkWaitElapsed,m_linkTrialElapsed;
    uint32_t m_linkTrialBaseMs=0;
    uint64_t m_linkTrialGen=0,m_linkSettledGen=0,m_linkRebootSerial=0,m_linkRebootGeneration=0;
    int m_linkWaitMs=0,m_linkWaitOverrideMs=0;
    bool m_linkConfirmBusy=false,m_linkSettlePending=false,m_linkNotReachable=false,m_linkNotReachablePins=false;
    bool m_linkNotReachableTransport=false;
    QString m_linkNotReachableOld,m_linkNotReachableNew;
    bool linkTrialActive() const;
    bool linkChangeStaged() const;
    void settlePendingLinkTrial();
    void clearLinkTrialState();
    bool m_loading=false,m_closing=false,m_groupsReady=false,m_setupPending=false;
    bool m_arming=false,m_armPending=false,m_disarmPending=false,m_disarmAgain=false;
    // The ARM reply arrived (accepted): a status settles "arming", but for one
    // Disarmed that may have been sampled before the ARM.
    bool m_armReplied=false,m_olderStatusSeen=false;
    // This window's ARM was accepted and no status sampled after it has shown
    // the device disarmed: only then does Monitor's manual command send values.
    bool m_ownArm=false;
    // Counts this window's accepted ARMs (Tune's Auto re-run belongs to one ARM).
    uint64_t m_armEpoch=0;
    bool m_ackPending=false,m_linkLost=false,m_waitingDisarm=false;
    bool m_observingArmed=false,m_explicitDisarmAcknowledged=false;
    bool m_disarmWhenOpened=false,m_subsPending=false,m_subsAttempted=false;
    bool m_reconnecting=false,m_expectReboot=false,m_afterLoss=false,m_recorded=false,m_changesChecked=false;
    QString m_rebootCause;
    // What the previous connection knew, for the reboot notice after reconnect.
    struct Previous { QString id,name; bool dirty=false; std::optional<uint64_t> uptimeUs; };
    struct StaleSub { uint8_t id,loop,epoch; std::vector<Ref> refs; };
    std::vector<StaleSub> m_staleSubs;
    QString m_staleId;
    QElapsedTimer m_rebootElapsed,m_diagElapsed;
    bool m_savedBeforeReboot=false;
    void clearRebootExpectation();
    std::optional<Previous> m_previous;
    std::optional<DiagInfo> m_diag;
    uint64_t m_setupGeneration=0,m_subsGeneration=0;
    bool m_setupAttempted=false;
    std::optional<uint16_t> m_statusCounter;
    // refresh() and its parts, in their order.
    void refresh(const std::shared_ptr<Context> &,bool metadataEvent=false);
    void startBoot(Context &c,uint64_t generation);
    void notePendingSave(bool newBoot);
    void followStatus();
    void recordDevice();
    void settleReconnect();
    void followLinkTrial();
    void setUpDueGroups(Context &c);
    void setupGroups();
    // connection_loop_stats.cpp
    struct LoopStatsSetup;
    void setupLoopStats();
    void loopStatsFailed(Context &c,const Error &error);
    void pollLoopStats();
    struct OpRequest;
    void runOp(Op,const QString &name={});
    void expectReboot(Op op);
    void opFailed(const OpRequest &request,const Error &e);
    void opDone(const OpRequest &request);
    void rebootAccepted();
    void showRebootNotice(std::optional<uint8_t> reason,bool dirty,const QString &deviceId);
    void reconnectAfterReboot();
    void report(const Error &);
    // connection_close.cpp; finishClose() calls the ones below it in this order.
    void clearAndClose();
    void finishClose(bool lost=false);
    void readClosingReason();
    void endSession(Context *c);
    void resetForClose(bool lost);
    void endRunForClose(bool lost);
    QString unrestoredMode() const;
    void rememberLost(Context &c);
    void followClose(bool lost);
    void giveUpReconnect();
    // How long the requested reboot under way may take.
    int rebootWindowMs() const;
    void endUpdateForClose();
    bool current(const std::shared_ptr<Context> &) const;
    QString commonBlock() const;
    FileJobs m_imageFiles; // last: its results use the members above
};
} // namespace drivelink::gui
