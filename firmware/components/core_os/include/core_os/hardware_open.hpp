#pragma once

// How a module's hardware seam hands out a device object (mod_motor,
// mod_servo and mod_aux_link hardware seams; code_duplication/D-46, code_duplication/D-48).

#include <memory>
#include <utility>

#include "core_os/types.hpp"

namespace core_os {

/// The open of a hardware seam: `setup(*object)` claims and configures the
/// hardware and returns its error (a constructor's recorded `initError()`, or
/// an `open()` call). The object is handed out only when that is `kOk`;
/// otherwise it is destroyed, releasing whatever it claimed, and null comes
/// back. `err` is set either way. Start only: the object is allocated first.
template <class T, class Setup>
std::unique_ptr<T> openOrNull(std::unique_ptr<T> object, Err &err, Setup &&setup)
{
    err = std::forward<Setup>(setup)(*object);
    if (err != kOk) {
        return nullptr;
    }
    return object;
}

} // namespace core_os
