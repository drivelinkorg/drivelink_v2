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
    // The catalogue describes this device, so its item ids can be trusted.
    bool matched = false;
};

const std::expected<PlanningCatalogue, ConfigValidationIssue> &hardwareCatalogue();
HardwareEditor hardwareEditor(const PlanningCatalogue &, const DeviceSnapshot &, InstanceKey, const AuxDeclarations &);
std::vector<HardwareField> hardwareFields(const PlanningType &);
QString hardwareValue(const HardwareEditor &, HardwareField, uint32_t bits);
QVariantList hardwareChoices(const DeviceSnapshot &, const HardwareEditor &, HardwareField);
// The bus an aux node is wired to, and its type while the pending layout has it.
std::optional<InstanceKey> attachedBus(const PlanningType &, const ModelInstance &);
const PlanningType *attachedBusType(const PlanningCatalogue &, const DeviceSnapshot &, const PlanningType &, const ModelInstance &);
const hwcaps::Board *declaredBoard(const ModelInstance &aux, const AuxDeclarations &);
QVariantList auxBoardChoices(const PlanningCatalogue &, const DeviceSnapshot &, InstanceKey);
// Drop declarations whose node is gone or whose bus no longer accepts the
// board (rewired). Returns how many were dropped.
size_t pruneAuxDeclarations(const PlanningCatalogue &, const DeviceSnapshot &, AuxDeclarations &);

struct HardwareProposal {
    std::shared_ptr<const DeviceSnapshot> snapshot;
    InstanceKey key;
    std::vector<Ref> refs;
    std::vector<uint32_t> values;
    std::vector<std::string> affected_aux;
    QVariantList changes;
    QStringList warnings;
    QString problem;
};

HardwareProposal proposeHardware(const PlanningCatalogue &, std::shared_ptr<const DeviceSnapshot>, InstanceKey,
                                 const QStringList &fields, const AuxDeclarations &);

}
