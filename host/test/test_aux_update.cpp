#include "doctest.h"
#include "test_options.hpp"

#include <algorithm>
#include <array>
#include <asio.hpp>
#include <functional>
#include <thread>

#include "drivelink/aux_update.hpp"
#include "drivelink/protocol/core_codec.hpp"
#include "drivelink/protocol/framing.hpp"
#include "drivelink/protocol/gen/registry.hpp"

// The library against a scripted device: what it sends, and what it does when
// replies are lost or refused. host/test/aux_update_smoke.py runs the real
// path on vdev.
namespace {

using namespace drivelink;
namespace p = drivelink::protocol;
namespace au = p::aux_update;
using Op = p::defs::AuxUpdateOp;
using State = p::defs::AuxUpdateState;
using Kind = p::defs::AuxUpdateKind;
using Socket = asio::ip::tcp::socket;

constexpr uint8_t kFamily = 10;
constexpr au::NodeRef kNode{0x48, 0};

Bytes auxImage(size_t size = 3000, const char *version = "1.2.3", const char *name = "f411_spi")
{
    Bytes image(size);
    for (size_t i = 0; i < size; ++i) {
        image[i] = static_cast<uint8_t>(i * 7U);
    }
    auto d = p::appDescriptorPlaceholder({2, 0x0301, 0, version, name});
    std::fill(d.begin() + 48, d.begin() + 88, uint8_t{0x5A}); // build ID and ELF SHA-256
    std::copy(d.begin(), d.end(), image.begin() + 512);
    return image;
}

/// Takes the whole image without an aux behind it.
struct Device {
    au::Status status;
    Bytes got;
    uint16_t room = 1024;                    ///< `free` after each STATUS
    std::array<unsigned, 7> seen{};          ///< requests per op
    std::array<bool, 7> lose{};              ///< drop the op's next reply, after running it
    std::array<unsigned, 7> garble{};        ///< malform this many of the op's next replies, after running it
    std::array<unsigned, 7> drop{};          ///< drop this many of the op's next requests, unseen by the device
    bool dies_on_write = false;              ///< the aux is lost just before the next WRITE
    std::array<uint8_t, 2> refuse_begin{};   ///< result, detail
    State after_finish = State::Done;
    p::defs::AuxUpdateError error = p::defs::AuxUpdateError::None;

    asio::io_context io;
    asio::ip::tcp::acceptor listener{io, {asio::ip::address_v4::loopback(), 0}};
    std::thread worker;

    Device() { status.chunk = 512; }
    ~Device() { worker.join(); }
    void start()
    {
        worker = std::thread([this] {
            try {
                Socket socket(io);
                listener.accept(socket);
                socket.set_option(asio::ip::tcp::no_delay(true));
                while (true) {
                    serve(socket);
                }
            } catch (const asio::system_error &e) {
                CHECK((e.code() == asio::error::eof || e.code() == asio::error::connection_reset));
            }
        });
    }
    std::string endpoint() const { return "tcp://127.0.0.1:" + std::to_string(listener.local_endpoint().port()); }

private:
    void serve(Socket &s)
    {
        std::array<uint8_t, 7> h{};
        asio::read(s, asio::buffer(h));
        Bytes req(size_t{h[4]} + (size_t{h[5]} << 8U) + 2U);
        asio::read(s, asio::buffer(req));
        req.resize(req.size() - 2U);
        Bytes out{p::core_wire::kVersion, req[1], req[2], req[3], 0, 0};
        const auto refuse = [&](p::defs::Result r, p::defs::Detail d) {
            out[4] = static_cast<uint8_t>(r);
            out[5] = static_cast<uint8_t>(d);
        };
        if (req[2] != kFamily) {
            info(out);
            reply(s, out);
            return;
        }
        const uint8_t op = req[3];
        REQUIRE(op < seen.size());
        ++seen[op];
        if (drop[op] > 0U) {
            --drop[op];
            return;
        }
        p::wire::Reader r(req.data() + 4, req.size() - 4);
        std::array<uint8_t, au::kStatusBytes> body{};
        p::wire::Writer w(body.data(), body.size());
        size_t body_bytes = 0;
        switch (static_cast<Op>(op)) {
        case Op::Begin:
        case Op::Recover: {
            au::Begin begin;
            REQUIRE(au::readBegin(r, begin));
            if (refuse_begin[0] != 0U) {
                out[4] = refuse_begin[0];
                out[5] = refuse_begin[1];
                break;
            }
            status.kind = op == static_cast<uint8_t>(Op::Recover) ? Kind::Recovery : Kind::Update;
            status.node = begin.node;
            status.size = begin.size;
            status.sha256 = begin.sha256;
            status.state = State::Receiving;
            status.error = p::defs::AuxUpdateError::None;
            status.free = room;
            status.next_offset = static_cast<uint32_t>(got.size());
            break;
        }
        case Op::Write: {
            const uint32_t offset = r.readU32Le();
            const uint16_t n = r.readU16Le();
            REQUIRE(r.remaining() == n);
            if (std::exchange(dies_on_write, false)) {
                status.state = State::Error;
                status.error = p::defs::AuxUpdateError::LinkLost;
            }
            if (status.state != State::Receiving) {
                refuse(p::defs::Result::InvalidArgument, p::defs::Detail::WrongState);
                break;
            }
            if (offset != status.next_offset) {
                refuse(p::defs::Result::InvalidArgument, p::defs::Detail::AuxUpdateOffset);
            } else if (n > status.free) {
                refuse(p::defs::Result::Busy, p::defs::Detail::AuxUpdateFull);
            } else {
                got.insert(got.end(), req.end() - n, req.end());
                status.next_offset += n;
                status.free = static_cast<uint16_t>(status.free - n);
            }
            au::writeWriteAck(w, {status.next_offset, status.free});
            body_bytes = au::kWriteAckBytes;
            break;
        }
        case Op::Finish:
            CHECK(status.next_offset == status.size);
            status.state = after_finish;
            status.error = error;
            break;
        case Op::Abort: status = {}; status.chunk = 512; break;
        case Op::Status:
            au::writeStatus(w, status);
            body_bytes = au::kStatusBytes;
            status.free = room; // the aux drains the buffer
            status.programmed = status.next_offset;
            break;
        }
        out.insert(out.end(), body.begin(), body.begin() + static_cast<std::ptrdiff_t>(body_bytes));
        if (std::exchange(lose[op], false)) {
            return;
        }
        if (garble[op] > 0U) {
            --garble[op];
            out.push_back(0);
        }
        reply(s, out);
    }
    static void reply(Socket &s, const Bytes &payload)
    {
        Bytes frame(p::frameSize(payload.size()));
        p::encodeFrame(frame.data(), frame.size(), p::defs::msg::kCoreResponse, payload.data(), payload.size());
        asio::write(s, asio::buffer(frame));
    }
    static void text(Bytes &out, std::string_view s)
    {
        out.push_back(static_cast<uint8_t>(s.size()));
        out.push_back(0);
        out.insert(out.end(), s.begin(), s.end());
    }
    /// GET_INFO of a main with firmware 1.2.3 (as cli_replay.py's).
    static void info(Bytes &out)
    {
        out.push_back(p::core_wire::kVersion);
        text(out, "1.2.3");
        text(out, "0123456789abcdef");
        const auto fixed = parseHex("7b000000" "00100000" "0004" "02" "00" "00" "0602444c0000" "0100"
                                    "00000000" "01" "02" "0100" "7b000000" "01" "07");
        out.insert(out.end(), fixed.begin(), fixed.end());
        const std::string_view image = "esp32s3";
        out.insert(out.end(), image.begin(), image.end());
        out.push_back(3);
    }
};

const AuxUpdateProgress kCancel = [](const AuxUpdateStatus &) { return false; };

SessionOptions quick()
{
    SessionOptions options = testOptions();
    options.timeout = std::chrono::milliseconds(150);
    options.read_retries = 0;
    return options;
}

} // namespace

TEST_CASE("Aux image description reads the app descriptor and both digests")
{
    const auto bytes = auxImage();
    const auto image = describeAuxImage(bytes);
    CHECK(image.version == "1.2.3");
    CHECK(image.target.mcu_kind == 2);
    CHECK(image.target.board_id == 0x0301);
    CHECK(image.target.imageName() == "f411_spi");
    CHECK(image.sha256 == p::sha256(bytes));
    CHECK(image.elf_sha256[0] == 0x5A);
    CHECK_THROWS_AS(describeAuxImage(Bytes(3000)), Error);
    CHECK_THROWS_AS(describeAuxImage({}), Error);
    CHECK_THROWS_AS(loadAuxImage("no such file"), Error);
}

TEST_CASE("Aux versions compare as MAJOR.MINOR.PATCH")
{
    DeviceInfo main;
    AuxImage image;
    image.version = "1.2.3";
    for (const char *same : {"1.2.3", "1.2.3-vdev", "1.2.3+dirty"}) {
        main.firmware_version = same;
        CHECK(auxVersionMatches(image, main));
    }
    for (const char *other : {"1.2.4", "1.2.30", "1.2", "2.2.3"}) {
        main.firmware_version = other;
        CHECK_FALSE(auxVersionMatches(image, main));
    }
}

TEST_CASE("Aux update sends the image in order and reports progress")
{
    Device device;
    device.start();
    Session session(device.endpoint(), testOptions());
    Client client(session);
    const auto image = describeAuxImage(auxImage());
    unsigned calls = 0;
    const auto status = auxUpdate(client, kNode, image, {}, [&](const AuxUpdateStatus &) { return ++calls > 0; });
    CHECK(status.state == State::Done);
    CHECK(calls >= 2U);
    CHECK(device.got == image.bytes);
    CHECK(device.seen[4] == 0U); // no ABORT
}

TEST_CASE("Aux update goes on after lost or malformed BEGIN, WRITE and FINISH replies")
{
    Device device;
    SUBCASE("lost") { device.lose = {false, true, true, true, false, false, false}; }
    SUBCASE("malformed") { device.garble = {0, 1, 100, 1, 0, 0, 0}; }
    device.start();
    Session session(device.endpoint(), quick());
    Client client(session);
    const auto image = describeAuxImage(auxImage());
    CHECK(auxUpdate(client, kNode, image).state == State::Done);
    CHECK(device.got == image.bytes);
    CHECK(device.seen[1] == 1U); // STATUS showed that BEGIN had arrived
    CHECK(device.seen[4] == 0U);
}

TEST_CASE("Aux update: a BEGIN that never arrived is sent again, whatever the last update left")
{
    Device device;
    const auto image = describeAuxImage(auxImage());
    device.status.node = kNode;
    device.status.size = static_cast<uint32_t>(image.bytes.size());
    device.status.sha256 = image.sha256;
    SUBCASE("done") { device.status.state = State::Done; }
    SUBCASE("failed")
    {
        device.status.state = State::Error;
        device.status.error = p::defs::AuxUpdateError::LinkLost;
    }
    device.drop[1] = 1;
    device.start();
    Session session(device.endpoint(), quick());
    Client client(session);
    CHECK(auxUpdate(client, kNode, image).state == State::Done);
    CHECK(device.got == image.bytes);
    CHECK(device.seen[1] == 2U);
}

TEST_CASE("Aux update: another host's update is never aborted when BEGIN's outcome is unknown")
{
    Device device;
    device.status.state = State::Receiving; // another image
    device.status.size = 5;
    const char *says = "";
    SUBCASE("STATUS is lost too")
    {
        device.drop = {0, 1, 0, 0, 0, 1, 0};
        says = "may have begun";
    }
    SUBCASE("STATUS is malformed")
    {
        device.drop[1] = 1;
        device.garble[5] = 1;
        says = "may have begun";
    }
    SUBCASE("no BEGIN arrives")
    {
        device.drop[1] = 3;
        says = "didn't answer";
    }
    device.start();
    Session session(device.endpoint(), quick());
    Client client(session);
    const auto image = describeAuxImage(auxImage());
    CHECK_THROWS_WITH_AS(auxUpdate(client, kNode, image), doctest::Contains(says), Error);
    CHECK(device.seen[4] == 0U);
    CHECK(client.auxUpdateStatus().size == 5U);
}

TEST_CASE("Aux update says why the aux was lost between STATUS and WRITE")
{
    Device device;
    device.dies_on_write = true;
    device.start();
    Session session(device.endpoint(), testOptions());
    Client client(session);
    const auto image = describeAuxImage(auxImage());
    CHECK_THROWS_WITH_AS(auxUpdate(client, kNode, image), doctest::Contains("stopped answering"), Error);
    CHECK(device.seen[4] == 0U);
    CHECK(client.auxUpdateStatus().error == p::defs::AuxUpdateError::LinkLost); // still there to read
}

TEST_CASE("Aux recovery sends RECOVER, goes on after lost replies, and takes only a bootloader")
{
    Device device;
    // An update of the same image is another job.
    const auto boot = describeAuxImage(auxImage(3000, "0.0.9", "f411_boot_spi")); // no version check
    CHECK(isAuxBootloader(boot));
    device.status.node = kNode;
    device.status.size = static_cast<uint32_t>(boot.bytes.size());
    device.status.sha256 = boot.sha256;
    device.status.state = State::Receiving;
    device.drop[6] = 1;
    device.lose[2] = true;
    device.start();
    Session session(device.endpoint(), quick());
    Client client(session);
    const auto app = describeAuxImage(auxImage());
    CHECK_FALSE(isAuxBootloader(app));
    CHECK_THROWS_WITH_AS(auxRecover(client, kNode, app), doctest::Contains("not an aux bootloader"), Error);
    CHECK_THROWS_WITH_AS(auxUpdate(client, kNode, boot), doctest::Contains("only a recovery"), Error);
    CHECK(device.seen[6] == 0U);
    const auto status = auxRecover(client, kNode, boot);
    CHECK(status.state == State::Done);
    CHECK(status.kind == Kind::Recovery);
    CHECK(device.got == boot.bytes);
    CHECK(device.seen[6] == 2U);
    CHECK(device.seen[1] == 0U);
}

TEST_CASE("Aux recovery: its refusals, and what a cancelled one leaves")
{
    Device device;
    const auto boot = describeAuxImage(auxImage(3000, "1.2.3", "f411_boot_i2c"));
    const char *says = "";
    SUBCASE("wiring")
    {
        device.refuse_begin = {5, static_cast<uint8_t>(p::defs::Detail::AuxRecoveryWiring)};
        says = "needs boot0";
    }
    SUBCASE("image")
    {
        device.refuse_begin = {5, static_cast<uint8_t>(p::defs::Detail::AuxUpdateImage)};
        says = "not the bootloader for the aux's bus";
    }
    SUBCASE("cancelled") { says = "may have no bootloader"; }
    device.start();
    Session session(device.endpoint(), testOptions());
    Client client(session);
    CHECK_THROWS_WITH_AS(auxRecover(client, kNode, boot, {}, kCancel), doctest::Contains(says), Error);
    CHECK(device.seen[4] == (device.refuse_begin[0] == 0U ? 1U : 0U));
}

TEST_CASE("Aux update resumes where the device is")
{
    Device device;
    const auto image = describeAuxImage(auxImage());
    device.got.assign(image.bytes.begin(), image.bytes.begin() + 2048);
    device.start();
    Session session(device.endpoint(), testOptions());
    Client client(session);
    CHECK(auxUpdate(client, kNode, image).state == State::Done);
    CHECK(device.got == image.bytes);
    CHECK(device.seen[2] == 2U); // 952 bytes left
}

TEST_CASE("Aux update: a refused BEGIN aborts nothing; cancelling and a stall abort")
{
    Device device;
    const auto image = describeAuxImage(auxImage());
    SUBCASE("refused")
    {
        device.refuse_begin = {2, static_cast<uint8_t>(p::defs::Detail::AuxUpdateActive)};
        device.start();
        Session session(device.endpoint(), testOptions());
        Client client(session);
        try {
            (void)auxUpdate(client, kNode, image);
            FAIL("accepted a refusal");
        } catch (const DeviceError &e) {
            CHECK(e.detail == static_cast<uint8_t>(p::defs::Detail::AuxUpdateActive));
            CHECK(e.op == 1);
            CHECK(std::string(e.what()).find("another aux update") != std::string::npos);
        }
        CHECK(device.seen[4] == 0U);
    }
    SUBCASE("cancelled")
    {
        device.start();
        Session session(device.endpoint(), testOptions());
        Client client(session);
        CHECK_THROWS_WITH_AS(auxUpdate(client, kNode, image, {}, kCancel), doctest::Contains("run the same update again"), Error);
        CHECK(device.seen[4] == 1U);
    }
    SUBCASE("cancelled, and the ABORT gets no answer")
    {
        device.drop[4] = 100;
        device.start();
        Session session(device.endpoint(), testOptions());
        Client client(session);
        try {
            (void)auxUpdate(client, kNode, image, {}, [](const AuxUpdateStatus &) { return false; });
            FAIL("ended a cancelled update normally");
        } catch (const Error &e) {
            CHECK(e.kind == ErrorKind::Usage);
            CHECK(e.outcome_unknown);
        }
    }
    SUBCASE("stalled")
    {
        device.room = 0;
        device.start();
        Session session(device.endpoint(), testOptions());
        Client client(session);
        AuxUpdateOptions options;
        options.stall = std::chrono::milliseconds(50);
        CHECK_THROWS_WITH_AS(auxUpdate(client, kNode, image, options), doctest::Contains("no progress"), Error);
        CHECK(device.seen[4] == 1U);
    }
}

TEST_CASE("Aux update says why the device ended it, and checks the version first")
{
    Device device;
    device.after_finish = State::Error;
    device.error = p::defs::AuxUpdateError::Hash;
    device.start();
    Session session(device.endpoint(), testOptions());
    Client client(session);
    const auto other = describeAuxImage(auxImage(3000, "1.2.4"));
    CHECK_THROWS_WITH_AS(auxUpdate(client, kNode, other), doctest::Contains("blocks ARM"), Error);
    CHECK(device.seen[1] == 0U);
    AuxUpdateOptions options;
    options.allow_version_mismatch = true;
    CHECK_THROWS_WITH_AS(auxUpdate(client, kNode, other, options), doctest::Contains("SHA-256"), Error);
    CHECK(device.seen[4] == 0U); // STATUS keeps the error
    CHECK(client.auxUpdateStatus().error == p::defs::AuxUpdateError::Hash);
}

TEST_CASE("Aux update errors all have a message and a name")
{
    AuxUpdateStatus status;
    CHECK(auxUpdateProblem(status).empty());
    status.state = State::Error;
    for (const Kind kind : {Kind::Update, Kind::Recovery}) {
        status.kind = kind;
        for (uint8_t e = 1; e <= 12; ++e) {
            status.error = static_cast<p::defs::AuxUpdateError>(e);
            CHECK(auxUpdateProblem(status).find("(error ") == std::string::npos);
            CHECK(std::string(auxUpdateErrorName(status.error)) != "unknown");
        }
    }
    status.error = p::defs::AuxUpdateError::Rom;
    status.error_detail = 3;
    CHECK(auxUpdateProblem(status).find("(erase)") != std::string::npos);
    status.error_detail = 0;
    CHECK(auxUpdateProblem(status).find("(0)") != std::string::npos);
    CHECK(std::string(auxUpdateStateName(State::Error)) == "error");
}
