#pragma once

#include <cstdint>

#include "stm32_nor/w25q64.hpp"

namespace stm32_nor {

/// The NOR operation that failed, as an error code names it.
enum class Operation : uint8_t {
    Probe = 0,
    Read = 1,
    Program = 2,
    Erase = 3,
    Verify = 4,  // the identity, WIP, WEL and QE recheck before a format
};

/// A failed NOR operation as one negative storage error:
/// `-(100 + 16 * operation + result)`, so -100 - result for a probe. Every
/// value lies below littlefs's own errors (the lowest is -84), so a caller
/// can return it in place of littlefs's LFS_ERR_IO.
constexpr int32_t errorCode(Operation operation, Result result)
{
    return -(100 + 16 * static_cast<int32_t>(operation) + static_cast<int32_t>(result));
}

/// Whether `raw` is one of errorCode()'s values.
constexpr bool isErrorCode(int32_t raw)
{
    return raw <= errorCode(Operation::Probe, Result::Ok) &&
           raw >= errorCode(Operation::Verify, Result::VerifyFailed);
}

}  // namespace stm32_nor
