#pragma once

#include "drivelink/protocol/app_descriptor.hpp"

namespace target_stm32h723 {

/// This image's stamped descriptor; false for an unstamped image (a raw ELF
/// loaded by a debugger), whose ELF SHA is then unknown.
bool readAppDescriptor(drivelink::protocol::AppDescriptor &out);

} // namespace target_stm32h723
