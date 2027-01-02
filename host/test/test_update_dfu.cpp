// The method `dfu` against fake boards: its client, the chip check, the order of what it writes, and what the board runs afterwards.
#include "doctest.h"

#include "drivelink/update/error.hpp"
#include "fake_dfu.hpp"

namespace {
using namespace fake_dfu;
using fw_update::Phase;
constexpr DfuSettings kQuick{std::chrono::milliseconds(20), std::chrono::milliseconds(0), std::chrono::milliseconds(20), std::chrono::milliseconds(0), std::chrono::milliseconds(1), std::chrono::seconds(0)};
const FakeDriver kNoDriverStep;

struct Files
{
    Data boot, app;
};
Files filesOf(const Controller &controller, uint8_t seed, size_t app_size = 300'001)
{
    return {pattern(static_cast<uint8_t>(seed + 100), 30'000), makeApp(controller, seed, app_size)};
}
FirmwarePackage packageOf(const Controller &controller, const Files &files)
{
    FirmwarePackage package{firmware(controller, kNext), {}};
    const auto add = [&package](const std::string &role, uint32_t address, const Data &bytes) {
        package.record.files.push_back({role + ".bin", role, address, static_cast<uint32_t>(bytes.size()), {}});
        package.files.emplace(role + ".bin", bytes);
    };
    if (controller.mcu == McuKind::Stm32h723) {
        add("loader", 0x08000000, files.boot);
        add("app", kH723App, files.app);
    } else {
        add("bootloader", 0x08000000, files.boot);
        add("app", kF411App, files.app);
        add("record", kF411Record, recordOf(files.app));
    }
    return package;
}
std::string buildOf(uint8_t seed) { return drivelink::hex(Data(8, seed)); }

// The code of the failure, or what was said.
std::string install(const FakeStm32 &board, const Controller &controller, const FirmwarePackage &package, const CancelCheck &cancelled = {},
                    const std::string &endpoint = "dfu://357334493035", const DfuSettings &waits = kQuick)
{
    Item item{{}, "", Candidate{package.record}, {}, nullptr};
    if (controller.aux) {
        item.aux = uint8_t{5};
        item.label = "arm";
    }
    std::string said;
    const auto ended = outcome([&] { said = dfuMethod(board, board, kNoDriverStep, waits)->run({item, package, {endpoint, {}}, {}, cancelled}); });
    return ended == "ok" ? said : ended;
}
void flashed(FakeStm32 &board, const Files &files)
{
    board.put(0x08000000, files.boot);
    board.put(board.h723() ? kH723App : kF411App, files.app);
    if (!board.h723()) {
        board.put(kF411Record, recordOf(files.app));
    }
}
bool holds(const FakeStm32 &board, const Files &files)
{
    return board.has(0x08000000, files.boot) && board.has(board.h723() ? kH723App : kF411App, files.app);
}
// `stm32h723 0.3.3`, `blank`, or the code of the failure.
std::string looked(const FakeStm32 &board, const std::string &port = "dfu://357334493035", const DfuSettings &waits = kQuick)
{
    std::string said;
    const auto ended = outcome([&] {
        const auto found = dfuMethod(board, board, kNoDriverStep, waits)->look(port, false, {}, {}).value();
        CHECK(found.port == "dfu://357334493035");
        CHECK(found.id == "357334493035");
        CHECK(found.in_loader);
        CHECK(found.installed.mcu == static_cast<uint16_t>(board.chip.mcu));
        CHECK(found.aux == (!board.h723() && !found.installed.image.empty()));
        said = found.installed.image.empty() ? "blank" : found.installed.image + " " + found.installed.version;
    });
    return ended == "ok" ? said : ended;
}
} // namespace

TEST_CASE("dfu: the loader's text and the serial of a chip")
{
    CHECK(sectorsOf(kH723Text) == dfuChip(McuKind::Stm32h723).sectors);
    CHECK(sectorsOf(kF411Text) == dfuChip(McuKind::Stm32f411).sectors);
    for (const char *bad : {"", "@Option Bytes  /0x1FFFC000/01*016 e", "@Internal Flash", "@Internal Flash /0x08000000/", "@Internal Flash /0x08000000/8*128K",
                            "@Internal Flash /0x08000000/8*128Mg", "@Internal Flash /0x08000000/99999*128Kg", "@Internal Flash /0xZZ/8*128Kg",
                            "@Internal Flash /0x08000000/8*0Kg", "@Internal Flash /0x08000000/8*128Kg/0x08100000/8*128Kg",
                            "@Internal Flash /0x08000000/4*128Kg,4*128Kg"}) {
        CAPTURE(bad);
        CHECK(sectorsOf(bad).empty());
    }
    const std::array<uint8_t, 12> id{0x13, 0x00, 0x3B, 0x00, 0x02, 0x51, 0x35, 0x30, 0x36, 0x34, 0x38, 0x35};
    CHECK(dfuSerial(id) == "357334493035");
    CHECK(dfuSerial(std::span(id).first(6)).empty());
}

TEST_CASE("dfu client: nothing but the internal flash can be erased or written")
{
    for (const auto *controller : {&kH723, &kF411}) {
        FakeStm32 board(*controller);
        const auto &chip = board.chip;
        const auto port = board.open(board.serial);
        DfuClient client(*port, chip, board.block);
        board.requests.clear();
        const Data some(64, 1);
        // The option bytes of both chips, their OTP, the ROM, RAM, the registers, the ends of the flash, the inside of a sector.
        for (const uint32_t address : {0x1FFFC000U, 0x5200201CU, 0x40023C14U, 0x1FFF7800U, chip.id_address, 0x20000000U, 0x0U,
                                       0xFFFFFFFFU, chip.begin() - 32, chip.end(), chip.begin() + 32}) {
            CAPTURE(address);
            CHECK_THROWS_AS(client.erase(address), std::logic_error);
            if (address != chip.begin() + 32) {
                CHECK_THROWS_AS(client.write(address, some), std::logic_error);
                Data into(64);
                CHECK_THROWS_AS(client.read(address, into), std::logic_error);
            }
        }
        CHECK_THROWS_AS(client.write(chip.end() - 32, some), std::logic_error);
        CHECK_THROWS_AS(client.write(chip.begin() + 1, some), std::logic_error);
        CHECK_THROWS_AS(client.write(chip.begin(), {}), std::logic_error);
        CHECK(board.requests.empty());

        // The ID is read.
        CHECK(client.romId() == board.rom_id);
        client.erase(chip.begin());
        client.write(chip.end() - 64, some);
        Data into(64);
        client.read(chip.end() - 64, into);
        CHECK(into == some);
        for (const auto &request : board.requests) {
            if (request.kind == 1 && request.block == 0) {
                REQUIRE(request.data.size() == 5);
                CHECK((request.data[0] == 0x21 || request.data[0] == 0x41));
            }
        }
    }
    FakeStm32 board(kH723);
    const auto port = board.open(board.serial);
    // It still erases for a program that was ended.
    port->download(0, std::array<uint8_t, 5>{0x41, 0, 0, 0, 8});
    REQUIRE(port->status().state == 4);
    CHECK_NOTHROW(DfuClient(*port, board.chip, board.block));
    for (const unsigned block : {0U, 31U, 33U, 4096U}) {
        CHECK_THROWS_AS(DfuClient(*port, board.chip, static_cast<uint16_t>(block)), drivelink::Error);
    }
}

TEST_CASE("dfu: only the chip of the package is written")
{
    const auto h723 = packageOf(kH723, filesOf(kH723, 1));
    const auto f411 = packageOf(kF411, filesOf(kF411, 1));
    struct Case
    {
        const char *what;
        const Controller &controller;
        std::string text;
        std::optional<uint8_t> id;
        bool good;
    };
    const std::string wrong = "@Internal Flash   /0x08000000/16*128Kg";
    for (const auto &[what, controller, text, id, good] : std::initializer_list<Case>{
             {"H723", kH723, kH723Text, 0x93, true},
             {"H723 of V9.2", kH723, kH723Text, 0x92, true},
             {"H723 of V9.1 with its wrong text", kH723, wrong, 0x91, false},
             {"H743 with two banks", kH723, "@Internal Flash   /0x08000000/4*128Kg,4*128Kg", 0x91, false},
             {"H743 with a gap between its banks", kH723, "@Internal Flash   /0x08000000/8*128Kg/0x08100000/8*128Kg", 0x92, false},
             {"the wrong text in a later version", kH723, wrong, 0x93, false},
             {"no ID", kH723, kH723Text, std::nullopt, false},
             {"another ID", kH723, kH723Text, 0xD0, false},
             {"F411", kF411, kF411Text, 0xD0, true},
             {"F401 with the same flash", kF411, kF411Text, 0xD1, false},
             {"F411 with less flash", kF411, "@Internal Flash  /0x08000000/04*016Kg,01*064Kg,01*128Kg", 0xD0, false},
             {"F411 without its ID", kF411, kF411Text, std::nullopt, false}}) {
        CAPTURE(what);
        FakeStm32 board(controller);
        board.text = text;
        board.rom_id = id;
        const auto said = install(board, controller, controller.aux ? f411 : h723);
        CHECK((said == "other_chip") == !good);
        CHECK(board.erased.empty() == !good);
    }
    // The package for the other chip.
    FakeStm32 board(kF411);
    CHECK(install(board, kH723, h723) == "other_chip");
    CHECK(board.erased.empty());
}

TEST_CASE("dfu: a blank board and an update, with what is there already left alone")
{
    for (const auto *controller : {&kH723, &kF411}) {
        CAPTURE(controller->image);
        FakeStm32 board(*controller);
        auto files = filesOf(*controller, 1);
        const auto said = install(board, *controller, packageOf(*controller, files));
        CHECK(said.ends_with("runs " + kNext + " (build " + buildOf(1) + ")."));
        CHECK(holds(board, files));
        CHECK(board.erased.contains(0x08000000));

        // The same loader, another app, smaller than one sector. An H723 loses the old one's other two sectors too.
        board.enter();
        board.erased.clear();
        files.app = makeApp(*controller, 2, 5000);
        CHECK(install(board, *controller, packageOf(*controller, files)).ends_with(buildOf(2) + ")."));
        CHECK(holds(board, files));
        CHECK(board.erased == (controller->aux ? std::set<uint32_t>{kF411Record, kF411App} : std::set<uint32_t>{kH723App, kH723App + 0x20000, kH723App + 0x40000}));
        // One byte more than whole blocks.
        board.enter();
        files.app = makeApp(*controller, 4, 8193);
        CHECK(install(board, *controller, packageOf(*controller, files)).ends_with(buildOf(4) + ")."));
        CHECK(holds(board, files));
        // The whole flash.
        board.enter();
        files.app = makeApp(*controller, 3, controller->aux ? 475'136 : 917'504);
        CHECK(install(board, *controller, packageOf(*controller, files)).ends_with(buildOf(3) + ")."));
        CHECK(holds(board, files));
    }
}

TEST_CASE("dfu: an H723 that runs is sent to its loader, an F411 waits for its buttons")
{
    FakeStm32 board(kH723);
    flashed(board, filesOf(kH723, 1));
    board.reset();
    REQUIRE(board.running == buildOf(1));
    CHECK(install(board, kH723, packageOf(kH723, filesOf(kH723, 2)), {}, "serial://COM1").ends_with(buildOf(2) + ")."));
    CHECK(board.entered == 1);

    FakeStm32 aux(kF411);
    CHECK(install(aux, kF411, packageOf(kF411, filesOf(kF411, 1)), {}, "serial://COM1") == "needs_first");
    aux.in_loader = false;
    CHECK(install(aux, kF411, packageOf(kF411, filesOf(kF411, 1))) == "no_board");
}

TEST_CASE("dfu: packages that don't fit are refused before anything is erased")
{
    for (const auto *controller : {&kH723, &kF411}) {
        FakeStm32 board(*controller);
        const auto good = packageOf(*controller, filesOf(*controller, 1));
        for (const uint32_t address : {0x1FFFC000U, 0x5200201CU, 0x08000020U, 0U}) {
            for (size_t i = 0; i < good.record.files.size(); ++i) {
                auto package = good;
                package.record.files[i].address = address;
                CHECK(install(board, *controller, package) == "package");
            }
        }
        for (const auto &file : good.record.files) {
            auto package = good;
            package.files.at(file.name).clear();
            CHECK(install(board, *controller, package) == "package");
            package.files.at(file.name).assign(0x100000, 1);
            CHECK(install(board, *controller, package) == "package");
        }
        auto other = good;
        other.files.at("app.bin") = makeApp(controller->aux ? kH723 : kF411, 1, 5000);
        CHECK(install(board, *controller, other) == "image");
        other.files.at("app.bin") = pattern(1, 5000);
        CHECK(install(board, *controller, other) == "image");
        if (controller->aux) {
            other.files = good.files;
            other.files.at("app.bin")[0x200 + drivelink::protocol::kAppDescriptorBytes + 12] = 'X'; // no GNU build ID
            CHECK(install(board, *controller, other) == "image");
        }
        CHECK(board.requests.empty());
    }
}

TEST_CASE("dfu: a cut anywhere never leaves half an app that starts, and the next try ends it")
{
    for (const auto *controller : {&kH723, &kF411}) {
        CAPTURE(controller->image);
        const auto before = filesOf(*controller, 1, 140'001), after = filesOf(*controller, 2, 140'001);
        const auto package = packageOf(*controller, after);
        const auto prepare = [&](FakeStm32 &board) {
            flashed(board, before);
            board.reset();
            REQUIRE(board.running == buildOf(1));
            board.enter();
        };
        FakeStm32 whole(*controller);
        prepare(whole);
        constexpr int kMany = 1'000'000;
        whole.lose_after = kMany;
        REQUIRE(install(whole, *controller, package).ends_with(buildOf(2) + ")."));
        const int requests = kMany - whole.lose_after;
        // Spread over all of it, and each of the last ones, which make the app start.
        std::set<int> cuts;
        for (int i = 0; i < 24; ++i) {
            cuts.insert(requests * i / 24);
        }
        for (int i = 1; i <= 14; ++i) {
            cuts.insert(requests - i);
        }
        std::set<uint32_t> hit;
        for (const int cut : cuts) {
            CAPTURE(cut);
            FakeStm32 board(*controller);
            prepare(board);
            board.lose_after = cut;
            (void)install(board, *controller, package);
            hit.insert(board.last_sector);
            board.lose_after = -1;
            board.reset();
            if (board.running) {
                CHECK(board.has(controller->aux ? kF411App : kH723App, *board.running == buildOf(1) ? before.app : after.app));
            }
            const bool starts = board.running.has_value();
            board.enter();
            CHECK((looked(board) != "blank") == starts); // nothing else looks complete
            CHECK(install(board, *controller, package).ends_with(buildOf(2) + ")."));
        }
        // Each sector was cut, and once nothing was written yet.
        auto all = whole.erased;
        all.insert(0);
        CHECK(hit == all);
    }
}

TEST_CASE("dfu: old data behind an H723's app doesn't spoil a later installation")
{
    const auto large = filesOf(kH723, 1, 600'000), small = filesOf(kH723, 2, 140'001), other = filesOf(kH723, 3, 600'000);
    FakeStm32 board(kH723);
    flashed(board, large);
    board.reset();
    board.enter();
    REQUIRE(install(board, kH723, packageOf(kH723, small)).ends_with(buildOf(2) + ")."));
    CHECK(board.has(kH723App + 0x40000, Data(0xA0000, 0xFF)));
    // A larger one is stopped after it erased what is behind the small one.
    board.enter();
    board.erased.clear();
    CHECK(install(board, kH723, packageOf(kH723, other), [&] { return board.erased.contains(kH723App + 0x40000); }) == "cancelled");
    CHECK(install(board, kH723, packageOf(kH723, small)).ends_with(buildOf(2) + ")."));

    // Another tool erased only the app's two sectors, and the loader recorded the rest with the app. The same build again leaves it alone.
    FakeStm32 theirs(kH723);
    flashed(theirs, large);
    theirs.put(kH723App, Data(0x40000, 0xFF));
    flashed(theirs, small);
    theirs.reset();
    REQUIRE(theirs.running == buildOf(2));
    theirs.enter();
    CHECK(install(theirs, kH723, packageOf(kH723, small)).ends_with(buildOf(2) + ")."));
}

namespace {
// Two boards on one PC. `answers` is the one that a normal endpoint reaches.
class TwoBoards final : public DfuBus, public RunningBoards
{
  public:
    TwoBoards() { other.serial = "000000000001"; }
    std::vector<DfuBoard> list() const override
    {
        auto all = other.list();
        for (auto &board : wanted.list()) {
            all.push_back(std::move(board));
        }
        return all;
    }
    std::unique_ptr<DfuPort> open(const std::string &serial) const override { return serial == other.serial ? other.open(serial) : wanted.open(serial); }
    std::optional<std::string> build(const DfuChip &chip, const std::string &serial, const Link &link) const override
    {
        return wanted.build(chip, serial, link);
    }
    std::string enterLoader(const std::string &serial, const Link &link) const override { return answers->enterLoader(serial, link); }
    void confirm(const std::string &serial, const Link &link) const override { answers->confirm(serial, link); }

    FakeStm32 other{kH723}, wanted{kH723};
    const FakeStm32 *answers = &wanted;
};
} // namespace

TEST_CASE("dfu: with two boards, only the one that was named is written and confirmed")
{
    const auto before = filesOf(kH723, 1), after = filesOf(kH723, 2);
    const auto package = packageOf(kH723, after);
    const Item item{{}, "", Candidate{package.record}, {}, nullptr};
    for (const bool taken : {false, true}) { // the other one answers at the endpoint in the end
        CAPTURE(taken);
        TwoBoards boards;
        boards.wanted.unfinished(Phase::InstallRequested, after.app, before.app, before.app);
        if (taken) {
            boards.answers = &boards.other;
        }
        const auto ended = outcome([&] { (void)dfuMethod(boards, boards, kNoDriverStep, kQuick)->run({item, package, {"dfu://357334493035", {}}, {}, {}}); });
        CHECK(ended == (taken ? "held_back" : "ok"));
        CHECK(boards.wanted.confirmed == (taken ? 0 : 1));
        CHECK(holds(boards.wanted, after));
        CHECK(boards.other.requests.empty());
        CHECK(boards.other.erased.empty());
        CHECK(boards.other.confirmed == 0);
    }
}

TEST_CASE("dfu: a board that is slow to answer, or stalls when it leaves, still ends well")
{
    const auto before = filesOf(kH723, 1), after = filesOf(kH723, 2);
    FakeStm32 board(kH723);
    board.unfinished(Phase::InstallRequested, after.app, before.app, before.app);
    board.confirm_fails = 2;
    board.stalls_leaving = true;
    auto patient = kQuick;
    patient.answer = std::chrono::seconds(30); // only so that the test ends
    CHECK(install(board, kH723, packageOf(kH723, after), {}, "dfu://357334493035", patient).ends_with(buildOf(2) + ")."));
    CHECK(board.confirmed == 1);
    FakeStm32 never(kH723);
    never.confirm_fails = 1'000'000;
    CHECK(install(never, kH723, packageOf(kH723, after)) == "held_back");
}

TEST_CASE("dfu: protected flash is found by reading back, and stays protected")
{
    for (const auto *controller : {&kH723, &kF411}) {
        for (const auto &sector : dfuChip(controller->mcu).sectors) {
            CAPTURE(sector.address);
            FakeStm32 board(*controller);
            flashed(board, filesOf(*controller, 1));
            board.write_protected = {sector.address};
            const auto files = filesOf(*controller, 2);
            const auto said = install(board, *controller, packageOf(*controller, files));
            const auto end = (controller->aux ? kF411App : kH723App) + files.app.size();
            // The F411's bootloader takes two sectors, of which these files fill the second only in part.
            CHECK((said == "flash") == (sector.address < end));
        }
        FakeStm32 board(*controller);
        board.read_protected = true;
        CHECK(install(board, *controller, packageOf(*controller, filesOf(*controller, 2))) == "secured");
        CHECK(board.erased.empty());
        CHECK_FALSE(board.running);
    }
}

TEST_CASE("dfu: a cancel stops between two sectors, but never in the bootloader")
{
    for (const auto *controller : {&kH723, &kF411}) {
        const auto files = filesOf(*controller, 2);
        for (int polls = 0; polls < 6; ++polls) {
            CAPTURE(polls);
            FakeStm32 board(*controller);
            int asked = 0;
            const auto said = install(board, *controller, packageOf(*controller, files), [&] { return asked++ >= polls; });
            CHECK((said == "cancelled" || said.ends_with(buildOf(2) + ").")));
            CHECK((board.has(0x08000000, files.boot) || board.erased.empty()));
            if (said == "cancelled") {
                CHECK(board.in_loader);
                board.reset();
                CHECK_FALSE(board.running);
            }
        }
    }
}

TEST_CASE("dfu: an unfinished update in an H723's journal doesn't win")
{
    const auto before = filesOf(kH723, 1), other = filesOf(kH723, 3), wanted = filesOf(kH723, 2);
    for (const auto phase : {Phase::Idle, Phase::InstallRequested, Phase::Backup, Phase::Program, Phase::Trial, Phase::Rollback}) {
        for (const bool same : {false, true}) { // as what is written now
            CAPTURE(static_cast<int>(phase));
            CAPTURE(same);
            FakeStm32 board(kH723);
            flashed(board, before);
            const auto &left = same ? wanted.app : other.app;
            board.unfinished(phase, left, before.app, phase == Phase::Trial ? left : before.app);
            CHECK(install(board, kH723, packageOf(kH723, wanted)).ends_with(buildOf(2) + ")."));
            CHECK(holds(board, wanted));
            CHECK(board.entered <= 1);
            CHECK(board.confirmed == (same && (phase == Phase::InstallRequested || phase == Phase::Program) ? 1 : 0));
            // It stays after the next reset.
            board.reset();
            CHECK(board.running == buildOf(2));
        }
    }
}

TEST_CASE("dfu: a board that doesn't show its new firmware isn't called done")
{
    for (const auto *controller : {&kH723, &kF411}) {
        FakeStm32 board(*controller);
        board.silent = true;
        CHECK(install(board, *controller, packageOf(*controller, filesOf(*controller, 1))) == "unverified");
    }
}

TEST_CASE("dfu: the boards in their loader are listed, also those that can't be opened")
{
    FakeStm32 board(kH723);
    const auto method = dfuMethod(board, board, kNoDriverStep, kQuick);
    REQUIRE(method->find().size() == 1);
    CHECK(method->find()[0].port == "dfu://357334493035");
    CHECK(method->find()[0].text.find("STM32H723") != std::string::npos);
    board.problem = "it has no driver";
    board.serial = board.text = "";
    CHECK(method->find()[0].port.empty());
    CHECK(method->find()[0].text == "An STM32 in its USB loader, but it has no driver");
    board.in_loader = false;
    CHECK(method->find().empty());
}

TEST_CASE("dfu: a look says what the board has, and changes nothing")
{
    for (const auto *controller : {&kH723, &kF411}) {
        CAPTURE(controller->image);
        const auto has = std::string(controller->image) + " " + kNext;
        const auto files = filesOf(*controller, 1, 140'001);
        FakeStm32 board(*controller);
        CHECK(looked(board) == "blank");
        flashed(board, files);
        CHECK(looked(board) == has);
        CHECK(looked(board, "dfu://") == has); // the only one
        CHECK(looked(board, "dfu://000000000001") == "no_board");
        CHECK(board.erased.empty());
        CHECK(std::ranges::none_of(board.requests, [](const fake_dfu::Request &request) { return request.kind == 1 && request.block >= 2; }));
        CHECK(board.in_loader);

        // An app of something else, or of the other chip.
        board.put(controller->aux ? kF411App : kH723App, pattern(9, 5000));
        CHECK(looked(board) == "blank");
        board.put(controller->aux ? kF411App : kH723App, makeApp(controller->aux ? kH723 : kF411, 1, 5000));
        CHECK(looked(board) == "blank");

        // One that was cut, before the part that is written last.
        FakeStm32 cut(*controller);
        flashed(cut, filesOf(*controller, 1, 140'001));
        cut.put(controller->aux ? kF411Record : kH723App, Data(1024, 0xFF));
        CHECK(looked(cut) == "blank");

        board.read_protected = true;
        CHECK(looked(board) == "secured");
    }
    FakeStm32 old(kH723); // the first loader of an H723 describes its flash wrongly
    old.text = "@Internal Flash   /0x08000000/16*128Kg";
    old.rom_id = 0x91;
    CHECK(looked(old) == "other_chip");
    FakeStm32 gone(kH723);
    gone.lose_after = 5;
    CHECK(looked(gone) == "port");
    gone.in_loader = false;
    CHECK(looked(gone) == "no_board");
    TwoBoards both;
    CHECK(outcome([&] { (void)dfuMethod(both, both, kNoDriverStep, kQuick)->look("dfu://", false, {}, {}); }) == "other_device");
    CHECK(outcome([&] { (void)dfuMethod(both, both, kNoDriverStep, kQuick)->look("dfu://357334493035", false, {}, {}); }) == "ok");
}

TEST_CASE("dfu: a look waits for the user's buttons, and says so once")
{
    // In its loader once it was asked for several times.
    class Later final : public DfuBus
    {
      public:
        std::vector<DfuBoard> list() const override { return ++asked < 4 ? std::vector<DfuBoard>{} : board.list(); }
        std::unique_ptr<DfuPort> open(const std::string &serial) const override { return board.open(serial); }
        FakeStm32 board{kF411};
        mutable int asked = 0;
    } bus;
    auto patient = kQuick;
    patient.patience = std::chrono::seconds(30); // only so that the test ends
    std::vector<std::string> asks;
    const auto method = dfuMethod(bus, bus.board, kNoDriverStep, patient);
    CHECK(method->look("dfu://", false, [&](const MethodProgress &now) { asks.push_back(now.ask); }, {})->port == "dfu://357334493035");
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].contains("BOOT0"));
    bus.board.in_loader = false;
    CHECK(outcome([&] { (void)method->look("dfu://", false, {}, [] { return true; }); }) == "cancelled");
}

TEST_CASE("dfu: a board without a driver gets it when the user agreed, and nothing is written without it")
{
    const auto package = packageOf(kH723, filesOf(kH723, 1));
    const Item item{{}, "", Candidate{package.record}, {}, nullptr};
    const auto needy = [](FakeStm32 &board) {
        board.no_driver = true;
        board.problem = "it has no driver";
    };
    FakeStm32 board(kH723);
    needy(board);
    FakeDriver driver(&board);
    const auto method = dfuMethod(board, board, driver, kQuick);
    REQUIRE(method->find().size() == 1);
    CHECK(method->find()[0].needs_driver);
    CHECK(method->plan(item).text.contains("administrator"));
    CHECK(outcome([&] { (void)method->look("dfu://", false, {}, {}); }) == "driver"); // without the user's yes
    CHECK(driver.given == 0);
    driver.declined = true;
    CHECK(outcome([&] { (void)method->look("dfu://", true, {}, {}); }) == "driver");
    CHECK(outcome([&] { (void)method->run({item, package, {"dfu://357334493035", {}}, {}, {}}); }) == "driver");
    CHECK(driver.given == 2);
    CHECK(board.requests.empty());
    driver.declined = false;
    std::vector<std::string> phases;
    CHECK(method->look("dfu://", true, [&](const MethodProgress &now) { phases.emplace_back(now.phase); }, {})->port == "dfu://357334493035");
    CHECK(phases == std::vector<std::string>{"driver"});
    CHECK(driver.given == 3);

    // An installation finds that out by itself: a board that was sent to its loader shows only then.
    needy(board);
    CHECK(outcome([&] { (void)method->run({item, package, {"dfu://357334493035", {}}, {}, {}}); }) == "ok");
    CHECK(driver.given == 4);
    // One that has just appeared may have its driver a moment later: that is waited for.
    board.enter();
    needy(board);
    board.settles = 5;
    auto settling = kQuick;
    settling.settle = std::chrono::seconds(30); // only so that the test ends
    CHECK(outcome([&] { (void)dfuMethod(board, board, driver, settling)->look("dfu://", true, {}, {}); }) == "ok");
    CHECK(driver.given == 4);
    // A board that another program has open needs none.
    board.enter();
    board.problem = "another program has it open";
    CHECK(outcome([&] { (void)method->look("dfu://", true, {}, {}); }) == "port");
    CHECK(driver.given == 4);
}

TEST_CASE("dfu: what is said of a board that this user may not open, and of one that was sent to its loader in vain")
{
    FakeStm32 board(kH723);
    board.serial.clear(); // as on Linux
    board.problem = "this user may not open it";
    CHECK(looked(board, "dfu://357334493035") == "port");
    CHECK(looked(board, "dfu://") == "port");

    const auto package = packageOf(kH723, filesOf(kH723, 2));
    const Item item{{}, "", Candidate{package.record}, {}, nullptr};
    const auto message = [&](const FakeStm32 &at, const DfuDriver &driver, const std::string &endpoint) {
        try {
            (void)dfuMethod(at, at, driver, kQuick)->run({item, package, {endpoint, {}}, {}, {}});
        } catch (const UpdateError &error) {
            return std::string(codeName(error.code)) + ": " + error.what();
        }
        return std::string("ok");
    };
    FakeStm32 running(kH723);
    flashed(running, filesOf(kH723, 1));
    running.reset();
    running.no_driver = true;
    running.problem = "it has no driver";
    FakeDriver declined(&running);
    declined.declined = true;
    const auto said = message(running, declined, "serial://COM1");
    CHECK(said.starts_with("driver: "));
    CHECK(said.contains("Press NRST"));
    CHECK(running.in_loader);
    CHECK(running.erased.empty());
    FakeStm32 gone(kH723);
    gone.in_loader = false;
    CHECK_FALSE(message(gone, kNoDriverStep, "dfu://357334493035").contains("NRST"));
}

TEST_CASE("dfu: what is kept of an installation until everything is on the board")
{
    for (const auto *controller : {&kH723, &kF411}) {
        CAPTURE(controller->image);
        const auto files = filesOf(*controller, 2);
        const auto package = packageOf(*controller, files);
        const Item item{{}, "", Candidate{package.record}, {}, nullptr};
        std::string told; // `changes` and `complete`, as they come
        const auto run = [&](FakeStm32 &board, const CancelCheck &cancelled = {}, const std::string &named = {}) {
            told.clear();
            auto wanted = item;
            wanted.board = named;
            return outcome([&] {
                (void)dfuMethod(board, board, kNoDriverStep, kQuick)->run({wanted, package, {"dfu://357334493035", {}}, {}, cancelled,
                    [&](const std::string &id) { told += "changes:" + id + (board.erased.empty() ? " " : "! "); },
                    [&](const std::string &id) { told += "complete:" + id + (holds(board, files) ? " " : "! "); }});
            });
        };
        FakeStm32 board(*controller);
        CHECK(run(board, {}, "357334493035") == "ok");
        CHECK(told == "changes:357334493035 complete:357334493035 ");
        FakeStm32 stopped(*controller);
        CHECK(run(stopped, [&] { return !stopped.erased.empty(); }) == "cancelled");
        CHECK(told == "changes:357334493035 ");
        FakeStm32 untouched(*controller);
        CHECK(run(untouched, [] { return true; }) == "cancelled");
        CHECK(told.empty());
        untouched.requests.clear();
        CHECK(run(untouched, {}, "000000000001") == "other_device"); // the plan is for another one
        CHECK(untouched.requests.empty());
        CHECK(told.empty());
    }
    // An H723 that goes on with an older update isn't done: a cut there has to be completed too.
    const auto wanted = filesOf(kH723, 2), other = filesOf(kH723, 3);
    FakeStm32 board(kH723);
    flashed(board, filesOf(kH723, 1));
    board.unfinished(Phase::InstallRequested, other.app, filesOf(kH723, 1).app, filesOf(kH723, 1).app);
    const auto package = packageOf(kH723, wanted);
    std::string told;
    CHECK(outcome([&] {
              (void)dfuMethod(board, board, kNoDriverStep, kQuick)->run({{{}, "", Candidate{package.record}, {}, nullptr}, package, {"dfu://357334493035", {}}, {}, {},
                  [&](const std::string &) { told += 'c'; }, [&](const std::string &) { told += 'd'; }});
          }) == "ok");
    CHECK(told == "cdccd"); // changes, done, changes after all, and the second time
}

#ifdef _WIN32
extern "C" __declspec(dllimport) int __stdcall IsUserAnAdmin(); // of shell32, without the names of windows.h
TEST_CASE("dfu: this Windows has the driver for the boards")
{
    CHECK(windowsHasWinUsb());
    // No such board. Without administrator rights it doesn't get that far.
    CHECK(outcome([] { assignDfuDriver("000000000001"); }) == (IsUserAnAdmin() != 0 ? "no_board" : "driver"));
}
#endif

TEST_CASE("dfu: the identity line of an F411's console")
{
    const std::string line = "DriveLink aux F411 version=0.3.2 build=0123456789abcdef uid=13003b000251353036343835 dfu_serial=357334493035\r\n";
    const auto build = [](const std::string &text) { return consoleLineBuild(text, "357334493035").value_or("none"); };
    CHECK(build(line) == "0123456789abcdef");
    CHECK(build("ot=1\r\nDriveLink aux F411 ver\r\n" + line) == "0123456789abcdef");
    CHECK(build(line.substr(0, line.size() - 2)) == "none");
    CHECK(build("heartbeat up_ms=1\r\n") == "none");
    CHECK(consoleLineBuild(line, "000000000000") == std::nullopt);
}
