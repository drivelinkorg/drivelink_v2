#include "drivelink/aux_common/program_handler.hpp"

namespace drivelink::aux_common {

ProgramAnswer AppProgramHandler::handle(uint8_t request_id, const uint8_t *body, size_t len,
                                        std::span<uint8_t> /*out*/, TimeUs /*now*/)
{
    if (request_id != link::msg::kEnterBootloaderRequest) {
        // The app holds no update: only its bootloader takes one.
        return ProgramAnswer::reject(link::RejectReason::WrongState);
    }
    if (!link::decodeEmptyRequest(body, len)) {
        return ProgramAnswer::reject(link::RejectReason::Malformed);
    }
    return ProgramAnswer::respond(0, true);
}

void AppProgramHandler::responseDelivered(uint8_t request_id, TimeUs /*now*/)
{
    if (request_id == link::msg::kEnterBootloaderRequest) {
        m_entry.enterBootloader();
    }
}

} // namespace drivelink::aux_common
