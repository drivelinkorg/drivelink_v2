#include "drivelink/aux_bootloader/boot_decision.hpp"

namespace drivelink::aux_bootloader {

EntryDecision entryDecision(uint32_t csr, Request request)
{
    EntryDecision d;
    if (request == Request::Launch) {
        d.entry = Entry::Launch;
    } else if (request == Request::Enter) {
        d.entry = Entry::Hold;
        d.reason = link::HoldReason::Requested;
    } else {
        d.window = pinResetOnly(csr);
    }
    return d;
}

BootStart startBoot(SharedBlock &shared, ResetFlags &flags)
{
    BootStart start;
    const Request request = takeRequest(shared);
    start.csr = flags.take();
    start.decision = entryDecision(start.csr, request);
    return start;
}

link::HoldReason imageDecision(RecordState record, bool image_ok)
{
    switch (record) {
    case RecordState::None:
        return link::HoldReason::NoRecord;
    case RecordState::Invalidated:
        return link::HoldReason::Interrupted;
    case RecordState::Valid:
        break;
    }
    return image_ok ? link::HoldReason::None : link::HoldReason::BadImage;
}

} // namespace drivelink::aux_bootloader
