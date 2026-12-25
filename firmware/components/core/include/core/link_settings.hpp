#pragma once

#include <array>
#include <cstdint>
#include <span>

#include "drivelink/hwcaps/pin_set.hpp"
#include "core/status.hpp"
#include "core_os/kv_store.hpp"
#include "core_os/types.hpp"
#include "drivelink/hwcaps/board.hpp"
#include "drivelink/protocol/defs.hpp"
#include "drivelink/protocol/gen/type_system.hpp"

namespace core {

namespace defs = drivelink::protocol::defs;

/// The host link: the system settings `link.baud`, `link.tx_pin`,
/// `link.rx_pin` and `link.transport` (multi_controller/D-169). The rate and pins are the UART
/// link's; on a USB link they wait for a switch to UART.
struct LinkSettings {
    uint8_t baud = 0; ///< a `link.baud` value
    uint8_t tx_pin = 0;
    uint8_t rx_pin = 0;
    drivelink::hwcaps::LinkTransport transport = drivelink::hwcaps::LinkTransport::Uart;

    bool operator==(const LinkSettings &) const = default;
    uint32_t rate() const; ///< bits per second
    bool uart() const { return transport == drivelink::hwcaps::LinkTransport::Uart; }
    /// The same transport and, on UART, the same pins: a change of anything
    /// else is the short (rate) trial.
    bool sameWiring(const LinkSettings &o) const
    {
        return transport == o.transport && (!uart() || (tx_pin == o.tx_pin && rx_pin == o.rx_pin));
    }
    /// A change to `this` from `confirmed` that a boot must try: one with a
    /// UART link at either end. Between two USB links only the UART values
    /// change, which wait for a switch to UART: they are stored at once.
    bool needsTrial(const LinkSettings &confirmed) const
    {
        return !(*this == confirmed) && (uart() || confirmed.uart());
    }
    drivelink::hwcaps::PinSet pins() const; ///< the UART pins; none for a USB link
    uint32_t diagArg() const; ///< arg0 of `core.LinkReverted`: 0 for a USB link
};

/// The board's factory link (multi_controller/D-173): the rate default of protocol/defs/system.yaml,
/// the board's default transport and its factory UART pins (the YAML's where the
/// board offers no UART link).
LinkSettings factoryLink(const drivelink::hwcaps::Board &board);

/// True for a rate the enum has, a transport `board` offers and, where the board
/// offers a UART link, a TX and RX pair one of its UARTs joins (a pin in one of
/// `closed_groups` is not one; `hwcaps::isValidUartLink()`).
bool linkValid(const LinkSettings &link, const drivelink::hwcaps::Board &board,
               uint8_t closed_groups = drivelink::hwcaps::pin_group::kAll);

/// True for a system item that belongs to the link.
bool isLinkItem(uint16_t id);

/// The link in the system values `values` (by item index of `type`), and back.
/// Items missing from `values` read as `type`'s defaults.
LinkSettings linkFrom(const defs::TypeDesc &type, std::span<const uint32_t> values);
void linkInto(const defs::TypeDesc &type, const LinkSettings &link, std::span<uint32_t> values);

/// Storage for a board's running system descriptor.
struct SystemTypeStorage {
    std::array<defs::ItemDesc, defs::system::kItems.size()> items{};
    defs::TypeDesc desc{};
};

/// The running system descriptor on `board` (multi_controller/D-173): the generated one where
/// its link defaults are the board's factory link, else a copy in `storage`
/// with them. `storage` must outlive every use of the result. Setup only.
const defs::TypeDesc &systemTypeFor(const drivelink::hwcaps::Board &board, SystemTypeStorage &storage);

/// True if `type` is the generated system descriptor, or that descriptor with
/// only its link defaults set to `board`'s factory link: the board's identity
/// fixes those, so the descriptor hash counts it as no override.
bool isBoardSystemType(const defs::TypeDesc &type, const drivelink::hwcaps::Board &board);

namespace linkstore {

// NVS: the link has a namespace of its own, apart from the configuration's
// generations: `conf_a` / `conf_b`, the confirmed link by its own generation,
// and `trial`.
inline constexpr const char *kNamespace = "link";
inline constexpr const char *kConfirmedKeys[2] = {"conf_a", "conf_b"};
inline constexpr const char *kTrialKey = "trial";

/// `core.NvsWriteFailed` arg0 for this namespace (diag contract).
inline constexpr uint32_t kNvsArgLink = 0xFFFE;

enum class TrialState : uint8_t {
    None = 0,
    Armed = 1, ///< saved; the next normal boot runs it
    Used = 2,  ///< a boot ran it (or is running it): never run again
};

/// What the namespace holds. Anything missing or damaged (a format-1 record
/// from before M14 too) reads as the factory link and no trial.
struct Records {
    LinkSettings confirmed;
    uint32_t gen = 0; ///< of the confirmed record, 0 when there is none
    TrialState state = TrialState::None;
    LinkSettings trial; ///< meaningful unless `state` is None
};

/// A record whose link is not valid on `board` (with `closed_groups`) reads as missing.
Records load(core_os::KvStore &store, const drivelink::hwcaps::Board &board,
             uint8_t closed_groups = drivelink::hwcaps::pin_group::kAll);

/// Write the trial record, and note it in `records` on success.
[[nodiscard]] core_os::Err writeTrial(core_os::KvStore &store, Records &records, TrialState state, const LinkSettings &trial);

/// Write `link` as the confirmed one into the slot the current one is not in,
/// and read it back. On an error the current one stays.
[[nodiscard]] core_os::Err writeConfirmed(core_os::KvStore &store, Records &records, const LinkSettings &link);

} // namespace linkstore

/// `core.LinkReverted` arg1 (diag contract, protocol/defs/diag_codes.yaml).
inline constexpr uint32_t kLinkRevertTimeout = 1;
inline constexpr uint32_t kLinkRevertReset = 2;
inline constexpr uint32_t kLinkRevertOpen = 3; ///< its transport failed to open
inline constexpr uint32_t kLinkRevertStore = 4;

/// What the boot decided about the link.
struct LinkBoot {
    linkstore::Records records;
    LinkSettings factory;  ///< the board's factory link, the last fallback
    LinkSettings running;  ///< what the transport opens with
    bool trial = false;    ///< `running` is a trial
    bool recovery = false; ///< the trial is the recovery boot's factory link: no record holds it (multi_controller/D-170)
    bool deferred = false; ///< a saved trial waits for a later boot (safe mode, an unconfirmed image, recovery)

    /// The link of the next boot if nothing changes: what GET_PENDING shows.
    LinkSettings next() const { return deferred ? records.trial : records.confirmed; }
};

/// Read the records and decide. A trial is marked as used **before** this
/// returns, so before the transport opens on it: whatever ends it, the boot
/// after it uses the confirmed link. `hold` defers a saved trial. Reports
/// `core.LinkReverted` for a trial that an earlier boot did not confirm.
/// `recovery` (the board's recovery key at reset, multi_controller/D-170) runs the factory link
/// as a trial that stores nothing, unless it is the confirmed link already; a
/// saved trial waits as with `hold`.
LinkBoot bootLink(core_os::KvStore &store, bool hold, const drivelink::hwcaps::Board &board,
                  uint8_t closed_groups = drivelink::hwcaps::pin_group::kAll, bool recovery = false);

/// The transport failed to open on `link.running`: go to the link to try next
/// (a trial's confirmed link, then the factory one) and report it.
/// @return false when there is none left.
bool fallBackLink(LinkBoot &link, core_os::Err err);

} // namespace core
