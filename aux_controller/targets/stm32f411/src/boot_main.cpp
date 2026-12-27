// The aux F411 bootloader (aux_controller/bootloader/README.md, aux_controller/D-25 to aux_controller/D-33):
// bare metal, running from SRAM (src/boot_startup.s, linker/boot.ld), one
// image per bus (boot_spi, boot_i2c; aux_controller/D-29).
//
// - Every boot takes the request in the shared block and reads and clears the
//   reset flags (aux_controller/D-31), then quiets the core.
// - A Launch request (written before the reset that led here): start the app
//   at once, as after reset.
// - Otherwise it sets the 96 MHz clocks up, checks the installed image (the
//   record, its SHA-256 and its vector table) unless the app
//   asked to stay (ENTER_BOOTLOADER, Requested), and starts it, through a
//   software reset with a Launch request, unless it must hold: no record, an
//   interrupted update, a bad image, or a pin reset alone, which holds for
//   the 200 ms window first (aux_controller/D-26).
// - While it holds it serves the aux link from a polling loop, with no
//   channels (HELLO program 1) and the update requests (aux_controller/D-27), reloads the
//   IWDG and blinks the LED slowly (a hint only). BOOT_APP, once acked,
//   resets; the next boot checks the image and starts it.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "aux_f411/clock_plan.hpp"
#include "aux_f411/dfu_serial.hpp"
#include "aux_f411/session_seed.hpp"
#include "board_pins.hpp"
#include "boards/blackpill.hpp"
#include "clocks.hpp"
#include "drivelink/aux_bootloader/boot_decision.hpp"
#include "drivelink/aux_bootloader/shared_block.hpp"
#include "drivelink/aux_bootloader/updater.hpp"
#include "drivelink/aux_common/hal.hpp"
#include "drivelink/aux_common/identity.hpp"
#include "drivelink/aux_common/link_slave.hpp"
#include "drivelink/aux_runtime/schedule.hpp"
#include "drivelink/hwcaps/gen/boards.hpp"
#include "fw_update/crc32.hpp"
#include "shared_region.hpp"
#include "stm32_boot/app_vector.hpp"
#include "stm32_cm/vector_jump.hpp"
#include "stm32_device.h"
#include "stm32_flash/f4_flash.hpp"
#include "stm32_gpio/compensation.hpp"
#include "stm32_gpio/gpio.hpp"
#include "stm32_iwdg/iwdg.hpp"
#if !defined(DRIVELINK_F411_LINK_IMAGE)
#error "DRIVELINK_F411_LINK_IMAGE names the bootloader's bus (CMakeLists.txt)"
#elif DRIVELINK_F411_LINK_IMAGE == 0
#include "spi_transport.hpp"
#else
#include "i2c_transport.hpp"
#endif

// The bootloader's flash image, for its build ID (linker/boot.ld).
extern "C" const uint8_t _sram_image_load[];
extern "C" uint8_t _sram_image[];
extern "C" uint8_t _esram_image[];
extern "C" [[noreturn]] void auxF411Fault();

namespace {

namespace boot = drivelink::aux_bootloader;
namespace ac = drivelink::aux_common;
namespace hw = drivelink::hwcaps;
namespace link = drivelink::protocol::aux_link;

constexpr auto kLinkImage = static_cast<aux_f411::blackpill::LinkImage>(DRIVELINK_F411_LINK_IMAGE);
constexpr bool kSpi = DRIVELINK_F411_LINK_IMAGE == 0;

using aux_f411::kLed;
using aux_f411::kLedOn;
constexpr uint32_t kBlinkHalfPeriodUs = 500'000;

// The flash regions (memory_map.json, aux_controller/D-25): the app in sectors 3-7, the
// record in sector 2.
constexpr stm32_flash::f4::Range kAppSectors{DRIVELINK_F411_APP_FIRST_SECTOR, DRIVELINK_F411_APP_SECTORS};
constexpr stm32_flash::f4::Range kRecordSectors{DRIVELINK_F411_RECORD_FIRST_SECTOR, DRIVELINK_F411_RECORD_SECTORS};
constexpr uint32_t kAppOrigin = DRIVELINK_F411_APP_ORIGIN;
constexpr uint32_t kAppEnd = kAppOrigin + DRIVELINK_F411_APP_BYTES;
constexpr stm32_boot::MemoryRange kAppRam{DRIVELINK_F411_SRAM_ORIGIN,
                                          DRIVELINK_F411_SRAM_ORIGIN + DRIVELINK_F411_SRAM_BYTES};

const aux_f411::F411Board kBoard = aux_f411::blackpill::boardFor(kLinkImage);
const aux_f411::F411Board &board() { return kBoard; }

// ---- Time: TIM5 at 1 MHz, its wraps counted by its update interrupt --------

volatile uint32_t s_wraps = 0;

void startTime()
{
    RCC->APB1ENR |= RCC_APB1ENR_TIM5EN;
    (void)RCC->APB1ENR;
    TIM5->CR1 = TIM_CR1_URS;
    TIM5->PSC = aux_f411::kClocks.apb1_tim_hz / 1'000'000U - 1U;
    TIM5->ARR = UINT32_MAX;
    TIM5->EGR = TIM_EGR_UG;
    TIM5->SR = 0;
    TIM5->DIER = TIM_DIER_UIE;
    NVIC_ClearPendingIRQ(TIM5_IRQn);
    NVIC_EnableIRQ(TIM5_IRQn);
    TIM5->CR1 = TIM_CR1_URS | TIM_CR1_CEN;
}

int64_t nowUs()
{
    const uint32_t mask = __get_PRIMASK();
    __disable_irq();
    uint32_t high = s_wraps;
    const uint32_t low = TIM5->CNT;
    if ((TIM5->SR & TIM_SR_UIF) != 0U && low < 0x8000'0000U) {
        ++high; // wrapped, its interrupt not taken yet
    }
    __set_PRIMASK(mask);
    return static_cast<int64_t>((static_cast<uint64_t>(high) << 32) | low);
}

ac::TimeUs linkNow() { return drivelink::aux_runtime::linkTime(nowUs()); }

// ---- The link: no channels ---------------------------------------------------

/// The bootloader's Hal: every channel refused (LinkSlave refuses CONFIGURE
/// and START itself), the driver enable kept low, the straps as read at boot.
/// Only the link pins' drive is real.
class BootHal final : public ac::Hal {
public:
    explicit BootHal(uint8_t straps) : m_straps(straps) {}

    bool motorOpen(uint8_t, const ac::ResolvedChannel &) override { return false; }
    void motorWrite(uint8_t, uint16_t, bool) override {}
    void motorClose(uint8_t) override {}
    bool encoderOpen(uint8_t, const ac::ResolvedChannel &) override { return false; }
    int32_t encoderRead(uint8_t) override { return 0; }
    void encoderClose(uint8_t) override {}
    bool servoOpen(uint8_t, const ac::ResolvedChannel &) override { return false; }
    void servoWrite(uint8_t, uint16_t) override {}
    void servoClose(uint8_t) override {}
    void setDriverEnable(bool) override {}
    void setPinDrive(uint8_t pin, const hw::DriveLevelDesc &level) override
    {
        // LinkSlave passes the board's own link pins and an entry of its MCU's table.
        if (level.compensation) {
            stm32_gpio::enableCompensation();
        }
        stm32_gpio::setSpeed(stm32_gpio::fromCode(pin), static_cast<stm32_gpio::Speed>(level.register_value));
    }
    uint8_t readStraps() override { return m_straps; }

private:
    uint8_t m_straps;
};

// ---- Entering ------------------------------------------------------------------

/// RCC_CSR's reset flags: only RMVF or a power reset clears them (RM0383 §6.3.18).
class CsrFlags final : public boot::ResetFlags {
public:
    uint32_t take() override
    {
        const uint32_t csr = RCC->CSR;
        RCC->CSR |= RCC_CSR_RMVF;
        return csr;
    }
};

// ---- Leaving -------------------------------------------------------------------

/// What the handoff of this boot holds so far (written when it starts the app).
boot::Handoff s_handoff;

/// Start the app through a software reset with a Launch request, so it
/// starts from a clean reset; the handoff tells its boot line how it came.
[[noreturn]] void launchApp(uint32_t flags)
{
    boot::SharedBlock &shared = aux_f411::sharedBlock();
    s_handoff.flags |= flags;
    boot::writeHandoff(shared, s_handoff);
    boot::setRequest(shared, boot::Request::Launch);
    __DSB();
    NVIC_SystemReset();
}

class Actions final : public boot::BootActions {
public:
    /// BOOT_APP acked: the next boot checks the image and starts it. The
    /// handoff it leaves says a hold (and an install, if there was one) came first.
    void restart() override
    {
        boot::Handoff note;
        note.flags = boot::handoff_flag::kRequested | (m_installed ? boot::handoff_flag::kInstalled : 0U);
        boot::writeHandoff(aux_f411::sharedBlock(), note);
        __DSB();
        NVIC_SystemReset();
    }
    /// The reset window ran out.
    void launch() override { launchApp(boot::handoff_flag::kWindow); }
    bool vectorValid(uint32_t initial_sp, uint32_t reset_pc) const override
    {
        return stm32_boot::isValidAppVectorTable(initial_sp, reset_pc, &kAppRam, 1U, kAppOrigin, kAppEnd);
    }

    bool m_installed = false;
};

/// The flags a restart() before this boot left (it wrote a handoff with
/// no image).
uint32_t restartFlags(const boot::SharedBlock &shared)
{
    boot::Handoff note;
    if (!boot::readHandoff(shared, note)) {
        return 0;
    }
    return note.flags & (boot::handoff_flag::kRequested | boot::handoff_flag::kInstalled);
}

/// The bootloader's version (its build's MAJOR.MINOR.PATCH).
ac::Version version()
{
    ac::Version v;
    (void)ac::parseVersion(DRIVELINK_F411_VERSION, v);
    return v;
}

ac::SlaveIdentity makeIdentity(uint32_t clock_cycles)
{
    ac::SlaveIdentity id;
    const ac::Version v = version();
    id.fw_major = v.major;
    id.fw_minor = v.minor;
    id.fw_patch = v.patch;
    // The build ID: the CRC-32 of the bootloader's SRAM image in flash.
    id.build_id = fw_update::crc32(std::span<const uint8_t>(
        // NOLINTNEXTLINE(clang-analyzer-security.PointerSub): linker symbols, the ends of one image
        _sram_image_load, static_cast<size_t>(_esram_image - _sram_image)));
    id.mcu = link::McuKind::Stm32f411;
    std::array<uint8_t, aux_f411::kUidBytes> uid{};
    const auto *uid_bytes = reinterpret_cast<const volatile uint8_t *>(UID_BASE);
    for (size_t i = 0; i < uid.size(); ++i) {
        uid[i] = uid_bytes[i];
    }
    std::copy(uid.begin(), uid.end(), id.unique_id.begin());
    id.unique_id_len = static_cast<uint8_t>(uid.size());
    // A new session id (aux_controller/D-13), from the clock start-up's cycles and the time
    // the link started (no ADC noise here), after the app's or the last
    // boot's.
    id.session_id = aux_f411::takeSessionId({{}, clock_cycles, TIM5->CNT, uid});
    id.max_command_bytes = static_cast<uint16_t>(link::kMaxCommandFrameBytes);
    id.max_state_bytes = static_cast<uint16_t>(link::kMaxStateFrameBytes);
    return id;
}

} // namespace

extern "C" [[noreturn]] void auxF411Fault() { NVIC_SystemReset(); }

// Nothing is ever deleted (no heap); the vtables' deleting destructors name
// these, which would otherwise link the C library's allocator.
void operator delete(void *) noexcept { auxF411Fault(); }
void operator delete(void *, size_t) noexcept { auxF411Fault(); }

extern "C" void TIM5_IRQHandler()
{
    if ((TIM5->SR & TIM_SR_UIF) != 0U) {
        TIM5->SR = ~TIM_SR_UIF;
        (void)TIM5->SR;
        s_wraps = s_wraps + 1U;
    }
}

int main()
{
    boot::SharedBlock &shared = aux_f411::sharedBlock();
    CsrFlags reset_flags;
    const boot::BootStart start = boot::startBoot(shared, reset_flags);
    const boot::EntryDecision &decision = start.decision;
    // ROM DFU's Go jumps here without a reset and may leave its interrupts,
    // SysTick or PRIMASK as it had them (AN2606 §4.1).
    stm32_cm::quietCore();
    if (decision.entry == boot::Entry::Launch) {
        // The app checked out just before the reset that led here.
        stm32_cm::branchToVectorTable(kAppOrigin);
    }
    NVIC_SetPriorityGrouping(0U);
    __enable_irq();
    s_handoff.rcc_csr = start.csr;
    const ac::Version v = version();
    s_handoff.version = boot::packVersion(v.major, v.minor, v.patch);
    const uint32_t earlier = restartFlags(shared);
    boot::clearHandoff(shared);
    stm32_iwdg::feed();

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    if (!aux_f411::initClocks()) {
        aux_f411::clockFailureLoop(); // the IWDG, if the option bytes started it, resets and tries again
    }
    const uint32_t clock_cycles = DWT->CYCCNT;
    const uint8_t straps = aux_f411::initBoardPins(board().board);
    stm32_gpio::setOutput(kLed, !kLedOn);
    startTime();

    // The objects are static, about 19 KB that the main stack (8 KB,
    // memory_map.json) doesn't have to hold. Each is constructed here, in
    // this order. main() never returns, so none is destroyed.
    static stm32_flash::f4::F4Flash app_flash(kAppSectors, true);
    static stm32_flash::f4::F4Flash record_flash(kRecordSectors, true);
    static Actions actions;
    const boot::UpdaterConfig config{
        static_cast<uint8_t>(hw::McuKind::Stm32f411),
        static_cast<uint16_t>(kSpi ? hw::BoardId::WeactBlackpillF411AuxSpi : hw::BoardId::WeactBlackpillF411AuxI2c)};
    static boot::Updater updater(app_flash, record_flash, config, actions);

    const int64_t check_start = nowUs();
    const link::HoldReason image = updater.checkImage();
    s_handoff.sha_us = static_cast<uint32_t>(nowUs() - check_start);
    boot::ImageRecord record;
    if (updater.loadRecord(record) == boot::RecordState::Valid) {
        s_handoff.image_size = record.size;
    }
    if (decision.entry == boot::Entry::Hold) {
        updater.hold(decision.reason, linkNow()); // the app asked to stay
    } else if (image != link::HoldReason::None) {
        updater.hold(image, linkNow());
    } else if (decision.window) {
        updater.hold(link::HoldReason::Window, linkNow());
    } else {
        launchApp(earlier);
    }

    static BootHal hal(straps);
    const ac::SlaveIdentity identity = makeIdentity(clock_cycles);
    static ac::LinkSlave slave(board().board, identity, hal, &updater);
    if (slave.init(linkNow()) != ac::BoardError::None) {
        auxF411Fault(); // a board file the link refuses: no bootloader can run
    }
#if DRIVELINK_F411_LINK_IMAGE == 0
    static aux_f411::SpiTransport transport(board().spi);
#else
    static aux_f411::I2cTransport transport(board().i2c, aux_f411::kClocks.pclk1_hz);
#endif
    // The loop polls the transport, so its interrupt wakes nothing.
    if (transport.start(slave, aux_f411::LinkHooks{nowUs, nullptr, nullptr}) != 0) {
        auxF411Fault();
    }

    int64_t blink_at = nowUs();
    bool led = false;
    for (;;) {
        stm32_iwdg::feed();
        const int64_t now = nowUs();
        transport.service(now);
        if (slave.poll(drivelink::aux_runtime::linkTime(now))) {
            transport.replyChanged(now);
        }
        actions.m_installed = actions.m_installed || updater.state() == link::UpdateState::Installed;
        const bool holding = updater.holdReason() != link::HoldReason::Window;
        if (holding && now - blink_at >= kBlinkHalfPeriodUs) {
            blink_at = now;
            led = !led;
            stm32_gpio::write(kLed, led ? kLedOn : !kLedOn);
        }
    }
}
