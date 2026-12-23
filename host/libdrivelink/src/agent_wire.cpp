#include "drivelink/agent.hpp"
#include "drivelink/protocol/wire_codec.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>

namespace drivelink::agent
{
namespace
{
using protocol::wire::Reader;
using protocol::wire::Writer;

std::unexpected<Error> bad(const char *message)
{
    return std::unexpected(Error(ErrorKind::Protocol, message));
}

[[noreturn]] void usage(const char *message)
{
    throw Error(ErrorKind::Usage, message);
}

void checkString(const std::string &text, size_t min, size_t max, const char *what)
{
    if (text.size() < min || text.size() > max)
        usage(what);
}

void checkKind(uint8_t kind, const char *what)
{
    if (kind > kMaxClientKind)
        usage(what);
}

// Builds a body of exactly `size` bytes with `write`.
template <typename Write> Bytes encodeBody(size_t size, Write write)
{
    Bytes out(size);
    Writer writer(out.data(), out.size());
    write(writer);
    return out;
}

// Appends `size` bytes written by `write` to `out`.
template <typename Write> void appendBody(Bytes &out, size_t size, Write write)
{
    const size_t start = out.size();
    out.resize(start + size);
    Writer writer(out.data() + start, size);
    write(writer);
}

// Builds `header | body` for the Command, Response and Event envelopes.
Bytes withHeader(std::initializer_list<uint8_t> header, const Bytes &body)
{
    Bytes out;
    out.reserve(header.size() + body.size());
    out.insert(out.end(), header);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

// Splits an envelope into its N header bytes and its body. False when the
// payload is shorter than the header.
template <size_t N> bool splitHeader(std::span<const uint8_t> payload, std::array<uint8_t, N> &header, Bytes &body)
{
    if (payload.size() < N)
        return false;
    std::copy_n(payload.begin(), N, header.begin());
    body.assign(payload.begin() + N, payload.end());
    return true;
}

// Reads a whole body with `read(reader, data, value)`; `malformed` when it
// fails, bytes are missing or bytes are left over.
template <typename T, typename Read>
std::expected<T, Error> decodeWhole(std::span<const uint8_t> body, const char *malformed, Read read)
{
    Reader reader(body.data(), body.size());
    T value{};
    if (!read(reader, body.data(), value) || !reader.done())
        return bad(malformed);
    return value;
}

// `count u8 | item...`: checks every item before writing any.
template <typename T, typename Check, typename Size, typename Write>
Bytes encodeList(std::span<const T> items, const char *too_many, Check check, Size size, Write write)
{
    if (items.size() > 255)
        usage(too_many);
    for (const auto &item : items)
        check(item);
    Bytes out;
    out.push_back(static_cast<uint8_t>(items.size()));
    for (const auto &item : items)
        appendBody(out, size(item), [&](Writer &writer) { write(writer, item); });
    return out;
}

template <typename T, typename Read>
std::expected<std::vector<T>, Error> decodeList(std::span<const uint8_t> body, const char *empty, const char *malformed,
                                                const char *trailing, Read read)
{
    Reader reader(body.data(), body.size());
    const uint8_t count = reader.readU8();
    if (!reader.ok())
        return bad(empty);
    std::vector<T> items;
    items.reserve(count);
    for (uint8_t i = 0; i < count; ++i)
    {
        T item;
        if (!read(reader, body.data(), item))
            return bad(malformed);
        items.push_back(std::move(item));
    }
    if (!reader.done())
        return bad(trailing);
    return items;
}

size_t strSize(const std::string &text)
{
    return 1 + text.size();
}

void putString(Writer &writer, const std::string &text)
{
    writer.appendU8(static_cast<uint8_t>(text.size()));
    writer.appendBytes(reinterpret_cast<const uint8_t *>(text.data()), text.size());
}

// Reads `length u8 | bytes` with the length in min..max. `data` is the buffer the
// reader was built on, so the bytes can be copied out.
bool getString(Reader &reader, const uint8_t *data, size_t min, size_t max, std::string &out)
{
    const size_t length = reader.readU8();
    if (!reader.ok() || length < min || length > max || length > reader.remaining())
        return false;
    out.assign(reinterpret_cast<const char *>(data + reader.offset()), length);
    reader.skip(length);
    return reader.ok();
}

// `id u16 | name | kind u8`: a client as a device record's holder, a client
// list entry and a Lease event carry it.
void putClient(Writer &writer, uint16_t id, const std::string &name, uint8_t kind)
{
    writer.appendU16Le(id);
    putString(writer, name);
    writer.appendU8(kind);
}

bool getClient(Reader &reader, const uint8_t *data, uint16_t &id, std::string &name, uint8_t &kind)
{
    id = reader.readU16Le();
    if (!reader.ok() || !getString(reader, data, 0, kMaxString, name))
        return false;
    kind = reader.readU8();
    return reader.ok() && kind <= kMaxClientKind;
}

size_t recordSize(const DeviceRecord &record)
{
    return strSize(record.alias) + 2 + record.device_id.size() + strSize(record.name) + strSize(record.endpoint) + 1 + 2 +
           strSize(record.holder_name) + 1;
}

void checkRecord(const DeviceRecord &record)
{
    checkString(record.alias, 0, kMaxString, "agent device alias too long");
    checkString(record.name, 0, kMaxString, "agent device name too long");
    checkString(record.endpoint, 0, kMaxString, "agent device endpoint too long");
    checkString(record.holder_name, 0, kMaxString, "agent device holder name too long");
    if (record.online && record.device_id.empty())
        usage("online agent device is missing its ID");
    checkKind(record.holder_kind, "agent device holder kind is not an AgentClientKind");
}

void writeRecord(Writer &writer, const DeviceRecord &record)
{
    putString(writer, record.alias);
    writer.appendU8(record.online ? 1 : 0);
    protocol::writeDeviceId(writer, record.device_id, !record.online);
    putString(writer, record.name);
    putString(writer, record.endpoint);
    writer.appendU8(record.clients);
    putClient(writer, record.holder_id, record.holder_name, record.holder_kind);
}

bool readRecord(Reader &reader, const uint8_t *data, DeviceRecord &record)
{
    if (!getString(reader, data, 0, kMaxString, record.alias))
        return false;
    const uint8_t online = reader.readU8();
    if (!reader.ok() || online > 1)
        return false;
    record.online = online == 1;
    if (!protocol::readDeviceId(reader, record.device_id, !record.online))
        return false;
    if (!getString(reader, data, 0, kMaxString, record.name) || !getString(reader, data, 0, kMaxString, record.endpoint))
        return false;
    record.clients = reader.readU8();
    return reader.ok() && getClient(reader, data, record.holder_id, record.holder_name, record.holder_kind);
}

void checkClient(const ClientRecord &client)
{
    checkString(client.name, 0, kMaxString, "agent client name too long");
    checkKind(client.kind, "agent client kind is not an AgentClientKind");
}

size_t clientSize(const ClientRecord &client)
{
    return 2 + strSize(client.name) + 1 + 1;
}

void writeClient(Writer &writer, const ClientRecord &client)
{
    putClient(writer, client.client_id, client.name, client.kind);
    writer.appendU8(client.holder ? 1 : 0);
}

bool readClient(Reader &reader, const uint8_t *data, ClientRecord &client)
{
    if (!getClient(reader, data, client.client_id, client.name, client.kind))
        return false;
    const uint8_t holder = reader.readU8();
    if (!reader.ok() || holder > 1)
        return false;
    client.holder = holder == 1;
    return true;
}

void putF64(Writer &writer, double value)
{
    writer.appendU64Le(std::bit_cast<uint64_t>(value));
}

double getF64(Reader &reader)
{
    return std::bit_cast<double>(reader.readU64Le());
}

// Whether a fit's numbers can map times: ClockModel::map and uncertainty.
bool usableFit(const ClockModel &model)
{
    const auto bound = [](double value) { return std::isfinite(value) && value >= 0.0; };
    return std::isfinite(model.slope) && model.slope > 0.0 && bound(model.residual_us) && bound(model.min_rtt_us) &&
           bound(model.max_rtt_us);
}

constexpr size_t kClockModelSize = 69;
constexpr size_t kHistoryHeader = 2;
constexpr size_t kHistoryEntryFixed = 1 + 8 + 1;
} // namespace

Bytes encodeCommand(const Command &command)
{
    return withHeader({kVersion, command.seq, command.op}, command.body);
}

Bytes encodeResponse(const Response &response)
{
    return withHeader({kVersion, response.seq, response.op, response.result, response.detail}, response.body);
}

Bytes encodeEvent(const Event &event)
{
    return withHeader({kVersion, event.event}, event.body);
}

std::expected<Command, Error> decodeCommand(std::span<const uint8_t> payload)
{
    std::array<uint8_t, 3> header{};
    Command command;
    if (!splitHeader(payload, header, command.body))
        return bad("agent_command is shorter than its header");
    if (header[0] != kVersion)
        return bad("agent_command has an unsupported agent protocol version");
    command.seq = header[1];
    command.op = header[2];
    return command;
}

std::expected<DecodedResponse, Error> decodeResponse(std::span<const uint8_t> payload)
{
    std::array<uint8_t, 5> header{};
    DecodedResponse response;
    if (!splitHeader(payload, header, response.body))
        return bad("agent_response is shorter than its header");
    response.version = header[0];
    response.seq = header[1];
    response.op = header[2];
    response.result = header[3];
    response.detail = header[4];
    return response;
}

std::expected<Event, Error> decodeEvent(std::span<const uint8_t> payload)
{
    std::array<uint8_t, 2> header{};
    Event event;
    if (!splitHeader(payload, header, event.body))
        return bad("agent_event is shorter than its header");
    if (header[0] != kVersion)
        return bad("agent_event has an unsupported agent protocol version");
    event.event = header[1];
    return event;
}

Bytes encodeHello(const Hello &hello)
{
    checkString(hello.token, 1, kMaxToken, "agent hello token must be 1..128 bytes");
    checkString(hello.device, 0, kMaxDevice, "agent hello device is longer than 64 bytes");
    checkString(hello.client_name, 0, kMaxClientName, "agent hello client name is longer than 32 bytes");
    checkKind(hello.client_kind, "agent hello client kind is not an AgentClientKind");
    return encodeBody(1 + strSize(hello.token) + strSize(hello.device) + strSize(hello.client_name) + 1,
                      [&](Writer &writer) {
                          writer.appendU8(hello.core_version);
                          putString(writer, hello.token);
                          putString(writer, hello.device);
                          putString(writer, hello.client_name);
                          writer.appendU8(hello.client_kind);
                      });
}

std::expected<Hello, Error> decodeHello(std::span<const uint8_t> body)
{
    return decodeWhole<Hello>(body, "malformed agent Hello body", [](Reader &reader, const uint8_t *data, Hello &hello) {
        hello.core_version = reader.readU8();
        if (!reader.ok() || !getString(reader, data, 1, kMaxToken, hello.token) ||
            !getString(reader, data, 0, kMaxDevice, hello.device) ||
            !getString(reader, data, 0, kMaxClientName, hello.client_name))
            return false;
        hello.client_kind = reader.readU8();
        return reader.ok() && hello.client_kind <= kMaxClientKind;
    });
}

void appendDeviceRecord(Bytes &out, const DeviceRecord &record)
{
    checkRecord(record);
    appendBody(out, recordSize(record), [&](Writer &writer) { writeRecord(writer, record); });
}

Bytes encodeHelloAccepted(const HelloAccepted &accepted)
{
    Bytes out = encodeBody(3, [&](Writer &writer) {
        writer.appendU16Le(accepted.client_id);
        writer.appendU8(accepted.lobby ? 0 : 1);
    });
    if (!accepted.lobby)
        appendDeviceRecord(out, accepted.device);
    return out;
}

std::expected<HelloAccepted, Error> decodeHelloAccepted(std::span<const uint8_t> body)
{
    Reader reader(body.data(), body.size());
    HelloAccepted accepted;
    accepted.client_id = reader.readU16Le();
    const uint8_t kind = reader.readU8();
    if (!reader.ok() || kind > 1)
        return bad("malformed agent Hello accepted body");
    accepted.lobby = kind == 0;
    if (!accepted.lobby && !readRecord(reader, body.data(), accepted.device))
        return bad("malformed agent device record");
    if (!reader.done())
        return bad("agent Hello accepted body has trailing bytes");
    return accepted;
}

Bytes encodeDeviceList(std::span<const DeviceRecord> devices)
{
    return encodeList(devices, "agent device list has more than 255 entries", checkRecord, recordSize, writeRecord);
}

std::expected<std::vector<DeviceRecord>, Error> decodeDeviceList(std::span<const uint8_t> body)
{
    return decodeList<DeviceRecord>(body, "agent device list is empty", "malformed agent device record",
                                    "agent device list has trailing bytes", readRecord);
}

Bytes encodeVersionRefusal(const VersionRefusal &refusal)
{
    return Bytes{refusal.agent_version, refusal.core_version};
}

std::expected<VersionRefusal, Error> decodeVersionRefusal(std::span<const uint8_t> body)
{
    return decodeWhole<VersionRefusal>(body, "malformed agent version refusal body",
                                       [](Reader &reader, const uint8_t *, VersionRefusal &refusal) {
                                           refusal.agent_version = reader.readU8();
                                           refusal.core_version = reader.readU8();
                                           return true;
                                       });
}

Bytes encodeClosing(uint8_t reason)
{
    return Bytes{reason};
}

std::expected<uint8_t, Error> decodeClosing(std::span<const uint8_t> body)
{
    return decodeWhole<uint8_t>(body, "malformed agent Closing body", [](Reader &reader, const uint8_t *, uint8_t &reason) {
        reason = reader.readU8();
        return true;
    });
}

Bytes encodeClientList(std::span<const ClientRecord> clients)
{
    return encodeList(clients, "agent client list has more than 255 entries", checkClient, clientSize, writeClient);
}

std::expected<std::vector<ClientRecord>, Error> decodeClientList(std::span<const uint8_t> body)
{
    return decodeList<ClientRecord>(body, "agent client list is empty", "malformed agent client record",
                                    "agent client list has trailing bytes", readClient);
}

Bytes encodeTimePing(uint64_t agent_us)
{
    return encodeBody(8, [&](Writer &writer) { writer.appendU64Le(agent_us); });
}

std::expected<uint64_t, Error> decodeTimePing(std::span<const uint8_t> body)
{
    return decodeWhole<uint64_t>(body, "malformed agent TimePing body",
                                 [](Reader &reader, const uint8_t *, uint64_t &agent_us) {
                                     agent_us = reader.readU64Le();
                                     return true;
                                 });
}

Bytes encodeLease(const LeaseEvent &event)
{
    checkString(event.holder_name, 0, kMaxString, "agent lease holder name too long");
    checkKind(event.holder_kind, "agent lease holder kind is not an AgentClientKind");
    return encodeBody(2 + strSize(event.holder_name) + 1 + 2 + 1, [&](Writer &writer) {
        putClient(writer, event.holder_id, event.holder_name, event.holder_kind);
        writer.appendU16Le(event.previous_id);
        writer.appendU8(event.reason);
    });
}

std::expected<LeaseEvent, Error> decodeLease(std::span<const uint8_t> body)
{
    return decodeWhole<LeaseEvent>(body, "malformed agent Lease body",
                                   [](Reader &reader, const uint8_t *data, LeaseEvent &event) {
                                       if (!getClient(reader, data, event.holder_id, event.holder_name,
                                                      event.holder_kind))
                                           return false;
                                       event.previous_id = reader.readU16Le();
                                       event.reason = reader.readU8();
                                       return true;
                                   });
}

Bytes encodeClockModel(const ClockModel &model)
{
    return encodeBody(kClockModelSize, [&](Writer &writer) {
        writer.appendU8(static_cast<uint8_t>((model.offset_valid ? 1 : 0) | (model.drift_valid ? 2 : 0)));
        writer.appendU64Le(model.device_reference_us);
        writer.appendU64Le(model.host_reference_us);
        writer.appendU64Le(model.span_us);
        writer.appendU64Le(model.age_us);
        writer.appendU32Le(static_cast<uint32_t>(std::min<size_t>(model.samples, std::numeric_limits<uint32_t>::max())));
        putF64(writer, model.slope);
        putF64(writer, model.residual_us);
        putF64(writer, model.min_rtt_us);
        putF64(writer, model.max_rtt_us);
    });
}

std::expected<ClockModel, Error> decodeClockModel(std::span<const uint8_t> body)
{
    if (body.size() != kClockModelSize)
        return bad("agent ClockModel body is not 69 bytes");
    Reader reader(body.data(), body.size());
    ClockModel model;
    const uint8_t flags = reader.readU8();
    if ((flags & ~uint8_t{3}) != 0)
        return bad("agent ClockModel has reserved flag bits set");
    model.offset_valid = (flags & 1) != 0;
    model.drift_valid = (flags & 2) != 0;
    model.device_reference_us = reader.readU64Le();
    model.host_reference_us = reader.readU64Le();
    model.span_us = reader.readU64Le();
    model.age_us = reader.readU64Le();
    model.samples = reader.readU32Le();
    model.slope = getF64(reader);
    model.residual_us = getF64(reader);
    model.min_rtt_us = getF64(reader);
    model.max_rtt_us = getF64(reader);
    if (!reader.done())
        return bad("malformed agent ClockModel body");
    if (model.offset_valid && !usableFit(model))
        return bad("agent ClockModel is marked valid with an unusable fit");
    model.updated_us = 0;
    model.drift_ppm = (model.slope - 1.0) * 1e6;
    return model;
}

ClockModel composeClock(const ClockModel &device_to_agent, const ClockModel &agent_to_client)
{
    ClockModel result;
    result.offset_valid = device_to_agent.offset_valid && agent_to_client.offset_valid;
    result.drift_valid = device_to_agent.drift_valid && agent_to_client.drift_valid;
    result.updated_us = agent_to_client.updated_us;
    if (!result.offset_valid)
        return result;
    result.device_reference_us = device_to_agent.device_reference_us;
    const double mapped = std::round(agent_to_client.map(device_to_agent.host_reference_us));
    if (!(mapped > 0.0))
        result.host_reference_us = 0;
    else if (mapped >= 9223372036854775807.0)
        result.host_reference_us = static_cast<uint64_t>(std::numeric_limits<int64_t>::max());
    else
        result.host_reference_us = static_cast<uint64_t>(std::llround(mapped));
    result.slope = device_to_agent.slope * agent_to_client.slope;
    result.drift_ppm = (result.slope - 1.0) * 1e6;
    result.residual_us = device_to_agent.residual_us + agent_to_client.residual_us;
    result.min_rtt_us = device_to_agent.min_rtt_us + agent_to_client.min_rtt_us;
    result.max_rtt_us = device_to_agent.max_rtt_us + agent_to_client.max_rtt_us;
    result.span_us = std::min(device_to_agent.span_us, agent_to_client.span_us);
    result.samples = std::min(device_to_agent.samples, agent_to_client.samples);
    result.age_us = std::max(device_to_agent.age_us, agent_to_client.age_us);
    const uint64_t extra =
        device_to_agent.age_us > agent_to_client.age_us ? device_to_agent.age_us - agent_to_client.age_us : 0;
    result.updated_us = agent_to_client.updated_us >= extra ? agent_to_client.updated_us - extra : 0;
    if (!std::isfinite(mapped) || !usableFit(result))
    {
        ClockModel invalid;
        invalid.updated_us = agent_to_client.updated_us;
        return invalid;
    }
    return result;
}

std::vector<Bytes> encodeHistory(std::span<const HistoryEntry> entries, size_t max_body)
{
    for (const auto &entry : entries)
    {
        if (entry.body.size() > 255)
            usage("agent history entry body is longer than 255 bytes");
        if (kHistoryHeader + kHistoryEntryFixed + entry.body.size() > max_body)
            usage("agent history entry does not fit the event size");
    }
    if (max_body < kHistoryHeader)
        usage("agent history event size is too small");
    std::vector<Bytes> chunks;
    size_t index = 0;
    do
    {
        Bytes chunk{0, 0};
        size_t count = 0;
        while (index < entries.size() && count < 255 &&
               chunk.size() + kHistoryEntryFixed + entries[index].body.size() <= max_body)
        {
            const auto &entry = entries[index];
            appendBody(chunk, kHistoryEntryFixed + entry.body.size(), [&](Writer &writer) {
                writer.appendU8(entry.kind);
                writer.appendU64Le(entry.unix_ms);
                writer.appendU8(static_cast<uint8_t>(entry.body.size()));
                writer.appendBytes(entry.body.data(), entry.body.size());
            });
            ++count;
            ++index;
        }
        chunk[0] = index == entries.size() ? 1 : 0;
        chunk[1] = static_cast<uint8_t>(count);
        chunks.push_back(std::move(chunk));
    } while (index < entries.size());
    return chunks;
}

std::expected<HistoryChunk, Error> decodeHistory(std::span<const uint8_t> body)
{
    Reader reader(body.data(), body.size());
    const uint8_t last = reader.readU8();
    const uint8_t count = reader.readU8();
    if (!reader.ok() || last > 1)
        return bad("malformed agent History body");
    HistoryChunk chunk;
    chunk.last = last == 1;
    chunk.entries.reserve(count);
    for (uint8_t i = 0; i < count; ++i)
    {
        HistoryEntry entry;
        entry.kind = reader.readU8();
        entry.unix_ms = reader.readU64Le();
        const size_t length = reader.readU8();
        if (!reader.ok() || length > reader.remaining())
            return bad("malformed agent History entry");
        entry.body.assign(body.begin() + static_cast<std::ptrdiff_t>(reader.offset()),
                          body.begin() + static_cast<std::ptrdiff_t>(reader.offset() + length));
        reader.skip(length);
        chunk.entries.push_back(std::move(entry));
    }
    if (!reader.done())
        return bad("agent History body has trailing bytes");
    return chunk;
}

std::string formatDeviceId(const protocol::DeviceId &id)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string text;
    text.reserve(2 * id.size());
    for (const uint8_t byte : id)
    {
        text.push_back(digits[byte >> 4]);
        text.push_back(digits[byte & 0x0F]);
    }
    return text;
}

bool parseDeviceId(std::string_view text, protocol::DeviceId &id)
{
    if (text.empty() || text.size() % 2 != 0 || text.size() > 2 * protocol::kMaxDeviceIdBytes)
        return false;
    std::array<uint8_t, protocol::kMaxDeviceIdBytes> parsed{};
    const size_t size = text.size() / 2;
    for (size_t i = 0; i < size; ++i)
    {
        const char *const digits = text.data() + 2 * i;
        const auto [end, error] = std::from_chars(digits, digits + 2, parsed[i], 16);
        if (error != std::errc{} || end != digits + 2)
            return false;
    }
    return id.assign(std::span{parsed}.first(size));
}

bool tokenEquals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    uint8_t difference = 0;
    for (size_t i = 0; i < a.size(); ++i)
        difference |= static_cast<uint8_t>(static_cast<uint8_t>(a[i]) ^ static_cast<uint8_t>(b[i]));
    return difference == 0;
}
} // namespace drivelink::agent
