// The Aux page's selected node on LocalConnection: its settings, board,
// channels and live status. Everything it changes goes through Layout's
// operations (setParamText, setParamValue, declareAuxBoard), under their
// locks. The selection is the page's own: Layout's stays (aux_controller/D-53).
#include "connection_internal.hpp"

namespace drivelink::gui {

// Keeps the selection while the node exists; else the first one.
void LocalConnection::updateAuxSelection() {
    if(!ready()) {return;}
    const auto nodes=auxNodeKeys(true);
    if(const auto selected=parseNodeKey(m_auxSelected);selected && std::ranges::find(nodes,*selected)!=nodes.end()) {return;}
    m_auxSelected=nodes.empty()?QString():nodeKey(nodes.front().first,nodes.front().second);
}

void LocalConnection::selectAux(const QString &key) {
    const auto node=parseNodeKey(key);const auto nodes=auxNodeKeys(true);
    if(key==m_auxSelected || !node || std::ranges::find(nodes,*node)==nodes.end()) {return;}
    m_auxSelected=key;dropHiddenEdits();
    updateParams();syncLive();emit changed();emit liveChanged();
}

QVariantMap LocalConnection::auxNode() const {
    const auto node=parseNodeKey(m_auxSelected);
    if(!ready() || !m_snapshot || !node) {return {};}
    const auto &s=*m_snapshot;const auto *entry=anyEntry(s,*node);
    if(!entry) {return {};}
    const auto blocked=rebootBlocked();
    return {{"key",m_auxSelected},{"label",QString::fromStdString(entry->instance.label)},{"typeName",typeName(s,node->first)},
            {"loopName",loopName(s,entry->instance.loop)},{"staged",!configuredEntry(s,*node)},{"pending",pendingState(s,*node)},
            {"wiring",targetRows(*node,blocked).first},{"channels",auxChannels(s,*node)},{"hardware",m_auxHardware},{"driveNote",auxDriveNote(s,*node)},
            {"blocked",blocked},{"paramBlocked",liveParamBlocked()}};
}

QVariantMap LocalConnection::auxStatus() const {
    const auto node=parseNodeKey(m_auxSelected);
    if(!ready() || !m_snapshot || !node || !anyEntry(*m_snapshot,*node)) {return {};}
    const auto [plan,values]=liveOf(m_auxSelected);
    auto view=auxStatusView(*m_snapshot,*node,plan,values,m_auxHardware["boards"].toList());
    view["note"]=liveNoteOf(m_auxSelected,*node);
    return view;
}
} // namespace drivelink::gui
