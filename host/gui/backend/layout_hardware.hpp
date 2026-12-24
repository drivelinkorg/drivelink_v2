#pragma once

#include "layout_model.hpp"
#include <drivelink/allocation.hpp>

namespace drivelink::gui {

using AuxDeclarations = std::map<std::string, hwcaps::BoardId>;

struct HardwareField {
    uint16_t id;
    const PlanningPinNeed *need;
};

struct HardwareEditor {
    const PlanningType *type = nullptr;
    const ModelInstance *entry = nullptr;
    const hwcaps::Board *board = nullptr;
    const ModelInstance *aux = nullptr;
    // The fields are on an aux board. An aux node's own pins are on the main board.
    bool remote = false;
    std::vector<std::string> affected_aux;
    QString blocked;
    bool known_mismatch = false;
    // The main's board, whatever an aux reports. Set only on a device the
    // catalogue describes: its item ids can be trusted then.
    const hwcaps::Board *main = nullptr;
};

const std::expected<PlanningCatalogue, ConfigValidationIssue> &hardwareCatalogue();
HardwareEditor hardwareEditor(const PlanningCatalogue &, const DeviceSnapshot &, InstanceKey, const AuxDeclarations &);
std::vector<HardwareField> hardwareFields(const PlanningType &);
QString hardwareValue(const HardwareEditor &, HardwareField, uint32_t bits);
QVariantList hardwareChoices(const DeviceSnapshot &, const HardwareEditor &, HardwareField);
// The bus an aux node is wired to.
std::optional<InstanceKey> attachedBus(const PlanningType &, const ModelInstance &);
const hwcaps::Board *declaredBoard(const ModelInstance &aux, const AuxDeclarations &);
QVariantList auxBoardChoices(const PlanningCatalogue &, const DeviceSnapshot &, InstanceKey);
// Drop declarations whose node is gone or whose bus no longer accepts the
// board (rewired). Returns how many were dropped.
size_t pruneAuxDeclarations(const PlanningCatalogue &, const DeviceSnapshot &, AuxDeclarations &);

// The fields Auto-assign all assigns on one instance: required pins (with the
// chip selects its aux nodes use) and optional pins already set, each with its
// units. Only the unset ones, unless `reassign`.
std::vector<uint16_t> fieldsToAssign(const DeviceSnapshot &, const HardwareEditor &, InstanceKey, bool reassign);

// Why Auto-assign all can't plan this instance; empty when it can. Beyond the
// editor's own block, a bus whose aux nodes clash on their chip selects, or that
// can't get a pin it needs, blocks itself and the instances behind it.
QString assignAllBlocked(const PlanningCatalogue &, const DeviceSnapshot &, const HardwareEditor &, InstanceKey,
                         const AuxDeclarations &);

struct HardwareRequest {
    std::map<InstanceKey, std::vector<uint16_t>> fields;
    // Don't prefer the current values of these fields.
    bool reassign = false;
};

struct HardwareProposal {
    std::shared_ptr<const DeviceSnapshot> snapshot;
    // The Layout selection it belongs to; none for Auto-assign all.
    std::optional<InstanceKey> key;
    std::vector<AllocationBatch> batches;
    std::vector<std::string> affected_aux;
    QVariantList changes;
    QStringList warnings;
    QString problem;
};

// The batches that stage these boards' changes: one while they fit, else one per
// board. None when a single board has too many for a batch.
std::optional<std::vector<AllocationBatch>> batchBoards(std::vector<AllocationBatch> boards);

HardwareProposal proposeHardware(const PlanningCatalogue &, std::shared_ptr<const DeviceSnapshot>,
                                 const HardwareRequest &, const AuxDeclarations &);

}
