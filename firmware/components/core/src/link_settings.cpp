// The link settings and their NVS records (core/link_settings.hpp). Pure apart
// from the KvStore and the diag sink. Boot and config task only.

#include "core/link_settings.hpp"

#include <array>
#include <cstring>

#include "core/config_blob.hpp"
#include "core/persistence.hpp"
#include "core_os/diag_sink.hpp"
#include "drivelink/protocol/gen/diag_codes.hpp"
#include "drivelink/protocol/gen/type_system.hpp"
#include "drivelink/protocol/link.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include "drivelink/hwcaps/checker.hpp"

namespace core {

namespace {

namespace sys = defs::system;
namespace codes = defs::diag::codes::core;
namespace wire = drivelink::protocol::wire;
namespace hw = drivelink::hwcaps;

// Format 2 (M14) adds the transport; a format-1 record reads as missing.
constexpr uint8_t kFormat = 2;
// confirmed: fmt u8 | gen u32 | baud u8 | tx u8 | rx u8 | transport u8 | crc32
// trial:     fmt u8 | state u8 | baud u8 | tx u8 | rx u8 | transport u8 | crc32
constexpr size_t kConfirmedBytes = 13;
constexpr size_t kTrialBytes = 10;

/// Read a record of exactly N bytes whose CRC and format check out.
template <size_t N> bool readRecord(core_os::KvStore &store, const char *key, std::array<uint8_t, N> &out)
{
    size_t len = 0;
    if (store.get(linkstore::kNamespace, key, nullptr, len) != core_os::kOk || len != N) {
        return false;
    }
    if (store.get(linkstore::kNamespace, key, out.data(), len) != core_os::kOk || len != N) {
        return false;
    }
    wire::Reader crc(out.data() + (N - 4U), 4);
    return crc.readU32Le() == crc32(out.data(), N - 4U) && out[0] == kFormat;
}

template <size_t N> core_os::Err writeRecord(core_os::KvStore &store, const char *key, std::array<uint8_t, N> &bytes)
{
    wire::Writer crc(bytes.data() + (N - 4U), 4);
    crc.appendU32Le(crc32(bytes.data(), N - 4U));
    const core_os::Err err = store.set(linkstore::kNamespace, key, bytes.data(), bytes.size());
    if (err != core_os::kOk) {
        core_os::reportDiag(codes::kNvsWriteFailed, err, linkstore::kNvsArgLink, persist::kNvsOpWrite);
    }
    return err;
}

LinkSettings readLink(wire::Reader &r)
{
    LinkSettings link;
    link.baud = r.readU8();
    link.tx_pin = r.readU8();
    link.rx_pin = r.readU8();
    link.transport = static_cast<hw::LinkTransport>(r.readU8());
    return link;
}

void appendLink(wire::Writer &w, const LinkSettings &link)
{
    w.appendU8(link.baud);
    w.appendU8(link.tx_pin);
    w.appendU8(link.rx_pin);
    w.appendU8(static_cast<uint8_t>(link.transport));
}

/// Set `link`'s field for system item `id` to `value`.
void setLinkItem(LinkSettings &link, uint16_t id, uint32_t value)
{
    // A value past u8 cannot be: every link item is a u8 or a small enum.
    const auto v = static_cast<uint8_t>(value);
    switch (id) {
        case sys::kLinkBaud: link.baud = v; break;
        case sys::kLinkTxPin: link.tx_pin = v; break;
        case sys::kLinkRxPin: link.rx_pin = v; break;
        case sys::kLinkTransport: link.transport = static_cast<hw::LinkTransport>(v); break;
        default: break;
    }
}

uint32_t linkItem(const LinkSettings &link, uint16_t id, uint32_t other)
{
    switch (id) {
        case sys::kLinkBaud: return link.baud;
        case sys::kLinkTxPin: return link.tx_pin;
        case sys::kLinkRxPin: return link.rx_pin;
        case sys::kLinkTransport: return static_cast<uint32_t>(link.transport);
        default: return other;
    }
}

/// The link of `type`'s item defaults.
LinkSettings linkDefaults(const defs::TypeDesc &type)
{
    LinkSettings link;
    for (const defs::ItemDesc &item : type.items) {
        setLinkItem(link, item.id, item.default_bits);
    }
    return link;
}

bool sameSpan(auto a, auto b)
{
    return a.data() == b.data() && a.size() == b.size();
}

/// The same text, or both null. Compares contents: a string literal's address
/// may differ between translation units.
bool sameText(const char *a, const char *b)
{
    return a == b || (a != nullptr && b != nullptr && std::strcmp(a, b) == 0);
}

/// Every field of the two items is the same but the default.
bool sameButDefault(const defs::ItemDesc &a, const defs::ItemDesc &b)
{
    return a.id == b.id && a.kind == b.kind && a.type == b.type && a.flags == b.flags && sameText(a.name, b.name) &&
           sameText(a.unit, b.unit) && sameText(a.description, b.description) && a.min_bits == b.min_bits &&
           a.max_bits == b.max_bits && a.has_min == b.has_min && a.has_max == b.has_max &&
           sameSpan(a.enum_values, b.enum_values) && sameText(a.ref, b.ref) && a.runs_in == b.runs_in &&
           sameSpan(a.args, b.args) && sameSpan(a.results, b.results) && a.blob == b.blob;
}

bool readConfirmed(core_os::KvStore &store, size_t slot, uint32_t &gen, LinkSettings &link)
{
    std::array<uint8_t, kConfirmedBytes> bytes{};
    if (!readRecord(store, linkstore::kConfirmedKeys[slot], bytes)) {
        return false;
    }
    wire::Reader r(bytes.data() + 1, bytes.size() - 1U);
    gen = r.readU32Le();
    link = readLink(r);
    return gen != 0U && (gen & 1U) == slot;
}

void reportReverted(const LinkSettings &link, uint32_t cause, core_os::Err err = core_os::kOk)
{
    core_os::reportDiag(codes::kLinkReverted, err, link.diagArg(), cause);
}

} // namespace

uint32_t LinkSettings::rate() const
{
    return drivelink::protocol::linkBaudRate(baud);
}

hw::PinSet LinkSettings::pins() const
{
    hw::PinSet set;
    if (uart()) {
        set.insert(tx_pin);
        set.insert(rx_pin);
    }
    return set;
}

uint32_t LinkSettings::diagArg() const
{
    if (!uart()) {
        return 0U;
    }
    return ((rate() / 100U) << 16U) | (static_cast<uint32_t>(tx_pin) << 8U) | rx_pin;
}

LinkSettings factoryLink(const hw::Board &board)
{
    LinkSettings link = linkDefaults(sys::kDesc);
    if (hw::offersUartLink(board)) {
        link.tx_pin = board.link_tx_pin;
        link.rx_pin = board.link_rx_pin;
    }
    if (hw::offersTransport(board, board.link_transport)) {
        link.transport = board.link_transport;
    }
    return link;
}

bool linkValid(const LinkSettings &link, const hw::Board &board, uint8_t closed_groups)
{
    if (link.rate() == 0U || !hw::offersTransport(board, link.transport)) {
        return false;
    }
    return !hw::offersUartLink(board) || hw::isValidUartLink(board, link.tx_pin, link.rx_pin, closed_groups);
}

bool isLinkItem(uint16_t id)
{
    return id == sys::kLinkBaud || id == sys::kLinkTxPin || id == sys::kLinkRxPin || id == sys::kLinkTransport;
}

LinkSettings linkFrom(const defs::TypeDesc &type, std::span<const uint32_t> values)
{
    LinkSettings link = linkDefaults(type);
    for (size_t i = 0; i < type.items.size() && i < values.size(); ++i) {
        setLinkItem(link, type.items[i].id, values[i]);
    }
    return link;
}

void linkInto(const defs::TypeDesc &type, const LinkSettings &link, std::span<uint32_t> values)
{
    for (size_t i = 0; i < type.items.size() && i < values.size(); ++i) {
        values[i] = linkItem(link, type.items[i].id, values[i]);
    }
}

const defs::TypeDesc &systemTypeFor(const hw::Board &board, SystemTypeStorage &storage)
{
    const LinkSettings factory = factoryLink(board);
    if (factory == linkDefaults(sys::kDesc)) {
        return sys::kDesc;
    }
    storage.items = sys::kItems;
    for (defs::ItemDesc &item : storage.items) {
        item.default_bits = linkItem(factory, item.id, item.default_bits);
    }
    storage.desc = sys::kDesc;
    storage.desc.items = storage.items;
    return storage.desc;
}

bool isBoardSystemType(const defs::TypeDesc &type, const hw::Board &board)
{
    if (&type == &sys::kDesc) {
        return true;
    }
    const defs::TypeDesc &generated = sys::kDesc;
    if (type.type_id != generated.type_id || !sameText(type.name, generated.name) ||
        type.loops != generated.loops || type.emergency_stop != generated.emergency_stop ||
        !sameSpan(type.pin_needs, generated.pin_needs) || type.frequency_param_id != generated.frequency_param_id ||
        type.remote_pin_needs != generated.remote_pin_needs || type.items.size() != generated.items.size()) {
        return false;
    }
    const LinkSettings factory = factoryLink(board);
    for (size_t i = 0; i < type.items.size(); ++i) {
        const defs::ItemDesc &item = type.items[i];
        const defs::ItemDesc &want = generated.items[i];
        if (!sameButDefault(item, want) || item.default_bits != linkItem(factory, want.id, want.default_bits)) {
            return false;
        }
    }
    return true;
}

namespace linkstore {

Records load(core_os::KvStore &store, const drivelink::hwcaps::Board &board, uint8_t closed_groups)
{
    Records records;
    records.confirmed = factoryLink(board);
    if (!hw::offersUartLink(board)) { return records; }
    for (size_t slot = 0; slot < 2U; ++slot) {
        uint32_t gen = 0;
        LinkSettings link;
        if (readConfirmed(store, slot, gen, link) && linkValid(link, board, closed_groups) && gen > records.gen) {
            records.gen = gen;
            records.confirmed = link;
        }
    }
    std::array<uint8_t, kTrialBytes> bytes{};
    if (readRecord(store, kTrialKey, bytes)) {
        wire::Reader r(bytes.data() + 1, bytes.size() - 1U);
        const uint8_t state = r.readU8();
        const LinkSettings link = readLink(r);
        const bool known =
            state == static_cast<uint8_t>(TrialState::Armed) || state == static_cast<uint8_t>(TrialState::Used);
        if (known && linkValid(link, board, closed_groups)) {
            records.state = static_cast<TrialState>(state);
            records.trial = link;
        }
    }
    return records;
}

core_os::Err writeTrial(core_os::KvStore &store, Records &records, TrialState state, const LinkSettings &trial)
{
    std::array<uint8_t, kTrialBytes> bytes{};
    wire::Writer w(bytes.data(), bytes.size());
    w.appendU8(kFormat);
    w.appendU8(static_cast<uint8_t>(state));
    appendLink(w, trial);
    const core_os::Err err = writeRecord(store, kTrialKey, bytes);
    if (err == core_os::kOk) {
        records.state = state;
        records.trial = trial;
    }
    return err;
}

core_os::Err writeConfirmed(core_os::KvStore &store, Records &records, const LinkSettings &link)
{
    // gen + 1 is in the other slot than gen: the current record stays.
    const uint32_t gen = records.gen + 1U;
    const size_t slot = gen & 1U;
    std::array<uint8_t, kConfirmedBytes> bytes{};
    wire::Writer w(bytes.data(), bytes.size());
    w.appendU8(kFormat);
    w.appendU32Le(gen);
    appendLink(w, link);
    const core_os::Err err = writeRecord(store, kConfirmedKeys[slot], bytes);
    if (err != core_os::kOk) {
        return err;
    }
    uint32_t stored_gen = 0;
    LinkSettings stored;
    if (!readConfirmed(store, slot, stored_gen, stored) || stored_gen != gen || !(stored == link)) {
        core_os::reportDiag(codes::kNvsWriteFailed, -1, kNvsArgLink, persist::kNvsOpWrite);
        return core_os::Err{-1};
    }
    records.gen = gen;
    records.confirmed = link;
    return core_os::kOk;
}

} // namespace linkstore

namespace {

LinkBoot decideLink(core_os::KvStore &store, bool hold, const hw::Board &board, uint8_t closed_groups)
{
    using linkstore::TrialState;
    LinkBoot link;
    link.factory = factoryLink(board);
    link.records = linkstore::load(store, board, closed_groups);
    linkstore::Records &records = link.records;
    link.running = records.confirmed;
    if (records.state == TrialState::None) {
        return link;
    }
    const bool same = records.trial == records.confirmed; // confirmed, only the closing write is missing
    if (same || records.state == TrialState::Used) {
        if (!same) {
            reportReverted(records.trial, kLinkRevertReset);
        }
        (void)linkstore::writeTrial(store, records, TrialState::None, records.trial);
        records.state = TrialState::None; // a failed write only repeats this at the next boot
        return link;
    }
    if (hold) {
        link.deferred = true;
        return link;
    }
    const core_os::Err err = linkstore::writeTrial(store, records, TrialState::Used, records.trial);
    if (err != core_os::kOk) {
        reportReverted(records.trial, kLinkRevertStore, err);
        link.deferred = true; // still armed: a later boot tries again
        return link;
    }
    link.running = records.trial;
    link.trial = true;
    return link;
}

} // namespace

LinkBoot bootLink(core_os::KvStore &store, bool hold, const hw::Board &board, uint8_t closed_groups, bool recovery)
{
    LinkBoot link = decideLink(store, hold || recovery, board, closed_groups);
    if (recovery && !(link.records.confirmed == link.factory)) {
        // A saved change not tried yet is dropped: after the recovery the
        // device is on the confirmed link or the one confirmed now, and the
        // host sees the confirmed link as the next one, with its pins. A
        // failed write keeps it held back, and LINK_CONFIRM drops it.
        if (link.deferred && linkstore::writeTrial(store, link.records, linkstore::TrialState::None,
                                                   link.records.trial) == core_os::kOk) {
            link.deferred = false;
        }
        link.running = link.factory;
        link.trial = true;
        link.recovery = true;
    }
    return link;
}

bool fallBackLink(LinkBoot &link, core_os::Err err)
{
    const LinkSettings failed = link.running;
    if (link.trial) {
        link.trial = false;
        link.recovery = false;
        link.running = link.records.confirmed;
    } else if (!(link.running == link.factory)) {
        link.running = link.factory;
    } else {
        return false;
    }
    reportReverted(failed, kLinkRevertOpen, err);
    return true;
}

} // namespace core
