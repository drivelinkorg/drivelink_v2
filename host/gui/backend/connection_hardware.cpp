#include "connection_internal.hpp"
#include <QPointer>
#include <algorithm>
#include <memory>
#include <span>

namespace drivelink::gui {

void LocalConnection::updateHardware() {
    m_hardware.clear();
    m_auxHardware.clear();
    m_drives = {};
    m_auxDrives = {};
    ++m_hardwareRevision;
    const auto &catalogue = hardwareCatalogue();
    if (!ready() || !m_snapshot || !catalogue) { return; }
    // A proposal planned with a dropped declaration is stale. The caller
    // emits changed().
    if (pruneAuxDeclarations(*catalogue, *m_snapshot, m_auxDeclarations) && (m_hardwareProposal || m_hardwarePlanning)) {
        ++m_hardwareRequest;
        m_hardwarePlanning = false;
        m_hardwareProposal.reset();
    }
    pruneClocks(*m_snapshot, m_busClocks);
    m_hardware = hardwareView(m_selected, m_drives);
    m_auxHardware = hardwareView(m_auxSelected, m_auxDrives);
}

QVariantMap LocalConnection::hardwareView(const QString &node, DriveView &drives) const {
    const auto &catalogue = hardwareCatalogue();
    const auto key = parseNodeKey(node);
    if (!key) { return {}; }
    const auto editor = hardwareEditor(*catalogue, *m_snapshot, *key, m_auxDeclarations);
    drives = driveView(*catalogue, *m_snapshot, editor, *key, m_auxDeclarations, m_busClocks);
    if (!editor.type || !editor.entry) { return {}; }
    QVariantMap rows;
    QVariantList fields;
    const auto *current = configuredEntry(*m_snapshot, *key);
    for (const auto field : hardwareFields(*editor.type)) {
        const auto &item = editor.type->config.items.at(field.id).descriptor;
        const auto pending = editor.entry->params.find(field.id);
        if (pending == editor.entry->params.end()) { continue; }
        const auto item_key = itemKey(key->first, key->second, field.id);
        const auto pending_text = hardwareValue(editor, field, valueBits(pending->second));
        QString current_text = pending_text;
        if (current) {
            const auto it = current->params.find(field.id);
            if (it != current->params.end()) { current_text = hardwareValue(editor, field, valueBits(it->second)); }
        }
        rows[item_key] = QVariantMap{{"choices", hardwareChoices(*m_snapshot, editor, field)},
            {"currentText", current_text}, {"pendingText", pending_text},
            {"blocked", editor.known_mismatch ? editor.blocked : QString()}};
        fields << QVariantMap{{"key", item_key}, {"name", QString::fromStdString(item.name)}, {"value", pending_text}};
    }
    rows.insert(drives.details);
    QVariantMap view{{"rows", rows}, {"fields", fields}, {"blocked", editor.blocked}, {"driveNotice", drives.notice}};
    if (editor.aux) {
        view["boards"] = auxBoardChoices(*catalogue, *m_snapshot, *key);
        const auto &instance = editor.aux->instance;
        view["auxKey"] = nodeKey(instance.type, instance.instance);
        view["auxLabel"] = QString::fromStdString(instance.label);
        const auto it = m_auxDeclarations.find(instance.label);
        view["declared"] = it == m_auxDeclarations.end() ? 0 : int(it->second);
    }
    return view;
}

void LocalConnection::declareAuxBoard(const QString &node, int id) {
    const auto key = parseNodeKey(node);
    const auto &catalogue = hardwareCatalogue();
    if (!key || !catalogue || !ready() || !m_snapshot) { return; }
    const auto editor = hardwareEditor(*catalogue, *m_snapshot, *key, m_auxDeclarations);
    if (!editor.aux) { return; }
    const auto choices = auxBoardChoices(*catalogue, *m_snapshot, *key);
    if (std::ranges::none_of(choices, [id](const auto &choice) { return choice.toMap().value("value").toInt() == id; })) { return; }
    const auto &label = editor.aux->instance.label;
    if (id == 0) { m_auxDeclarations.erase(label); }
    else { m_auxDeclarations[label] = static_cast<hwcaps::BoardId>(id); }
    cancelHardwareAllocation();
    updateParams();
    emit changed();
}

void LocalConnection::cancelHardwareAllocation() {
    if (!m_hardwareProposal && !m_hardwarePlanning) { return; }
    ++m_hardwareRequest;
    m_hardwarePlanning = false;
    m_hardwareProposal.reset();
    emit changed();
}

void LocalConnection::previewHardwareAllocation(const QStringList &fields) {
    const auto key = parseNodeKey(m_selected);
    if (!key || fields.isEmpty()) { return; }
    HardwareRequest request;
    for (const auto &field : fields) {
        const auto ref = parseItemKey(field);
        if (!ref || InstanceKey{ref->type, ref->instance} != *key) { return; }
        request.fields[*key].push_back(ref->item);
    }
    planHardware(std::move(request), key);
}

QVariantList LocalConnection::hardwareInstances() const {
    QVariantList result;
    const auto &catalogue = hardwareCatalogue();
    if (!ready() || !m_snapshot || !catalogue) { return result; }
    for (const auto &[key, entry] : m_snapshot->pending) {
        const auto editor = hardwareEditor(*catalogue, *m_snapshot, key, m_auxDeclarations);
        if (!editor.type || editor.type->pins.empty()) { continue; }
        const auto unset = fieldsToAssign(*m_snapshot, editor, key, false).size();
        const auto all = fieldsToAssign(*m_snapshot, editor, key, true).size();
        const auto blocked = assignAllBlocked(*catalogue, *m_snapshot, editor, key, m_auxDeclarations);
        // Nothing to assign: an aux node without its reset pin.
        if (!all && blocked.isEmpty()) { continue; }
        result << QVariantMap{{"key", nodeKey(key.first, key.second)}, {"label", QString::fromStdString(entry.instance.label)},
                              {"type", typeName(*m_snapshot, key.first)}, {"unset", int(unset)}, {"set", int(all - unset)},
                              {"blocked", blocked}};
    }
    return result;
}

void LocalConnection::previewHardwareAssignAll(const QStringList &instances, bool reassign) {
    const auto &catalogue = hardwareCatalogue();
    if (!catalogue || !ready() || !m_snapshot) { return; }
    HardwareRequest request{{}, reassign};
    for (const auto &instance : instances) {
        const auto key = parseNodeKey(instance);
        if (!key) { return; }
        request.fields[*key] = fieldsToAssign(*m_snapshot, hardwareEditor(*catalogue, *m_snapshot, *key, m_auxDeclarations), *key, reassign);
    }
    planHardware(std::move(request), {});
}

void LocalConnection::planHardware(HardwareRequest request, std::optional<InstanceKey> selection) {
    const auto &catalogue = hardwareCatalogue();
    const auto c = m_context;
    const auto session = c ? c->getSession() : nullptr;
    if (!catalogue || !session || !ready() || !m_snapshot || m_hardwarePlanning) { return; }
    const auto token = ++m_hardwareRequest;
    const QPointer<LocalConnection> self(this);
    const auto snapshot = m_snapshot;
    const auto declarations = m_auxDeclarations;
    m_hardwareProposal.reset();
    m_hardwarePlanning = true;
    emit changed();
    try {
        Client(*session).async([data = &*catalogue, snapshot, request = std::move(request), selection, declarations](Client &) {
            auto proposal = proposeHardware(*data, snapshot, request, declarations);
            proposal.key = selection;
            return proposal;
        }, [self, c, token](std::expected<HardwareProposal, Error> proposal) {
            if (!self || !self->current(c) || self->m_hardwareRequest != token) { return; }
            self->m_hardwarePlanning = false;
            if (proposal) { self->m_hardwareProposal = std::move(*proposal); }
            else { self->m_hardwareProposal.emplace().problem = errorText(proposal.error()); }
            emit self->changed();
        });
    } catch (const Error &e) {
        m_hardwarePlanning = false;
        m_hardwareProposal.emplace().problem = errorText(e);
        emit changed();
    }
}

void LocalConnection::stageHardwareAllocation() {
    if (!m_hardwareProposal || m_hardwareProposal->batches.empty() ||
        (m_hardwareProposal->key && m_hardwareProposal->key != parseNodeKey(m_selected))) { return; }
    if (!rebootBlocked().isEmpty()) {
        emit layoutResult("hardware", false, rebootBlocked());
        return;
    }
    auto proposal = *m_hardwareProposal;
    m_hardwareProposal->batches.clear();
    const auto id = deviceId();
    const auto c = m_context;
    const auto lease = c->leaseEpoch.load();
    const auto fence = c->safety.load();
    const auto total = int(proposal.changes.size());
    // Assignments staged before a later board's batch failed.
    const auto partial = std::make_shared<int>(0);
    runLayoutOp("hardware", [proposal = std::move(proposal), c, lease, fence, partial](Client &client) {
        const auto staged = stageAllocation(client, *proposal.snapshot, proposal.batches, proposal.affected_aux,
                                            [&] { return !c->retired && c->leaseEpoch == lease && c->safety == fence; });
        if (staged.error) {
            for (const auto &batch : std::span(proposal.batches).first(staged.batches)) { *partial += int(batch.refs.size()); }
            throw *staged.error;
        }
        return int(proposal.changes.size());
    }, [this, id](int count) {
        const auto message = tr("Staged %n hardware assignment(s)", nullptr, count);
        noteStaged(id, message);
        return message;
    }, {}, [this, id, partial, total](QString reason) {
        if (!*partial) { return reason; }
        noteStaged(id, tr("Staged %1 of %2 hardware assignments").arg(*partial).arg(total));
        return tr("Staged %1 of %2 assignments, then stopped: %3").arg(*partial).arg(total).arg(reason);
    });
}

}
