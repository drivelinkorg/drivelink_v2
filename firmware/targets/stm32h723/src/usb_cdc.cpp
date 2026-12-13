#include "usb_cdc.hpp"

#include <atomic>
#include <memory>
#include <mutex>

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"
#include "core_os/clock.hpp"
#include "core_os/device_identity.hpp"
#include "stm32_core_os/priorities.hpp"
#include "device/dcd.h"
#include "device/usbd_pvt.h"
#include "rtos_sync.hpp"
#include "stm32h7xx.h"
#include "stm32h7xx_ll_bus.h"
#include "stm32h7xx_ll_gpio.h"
#include "stoppable_task.hpp"
#include "tusb.h"

namespace {

using namespace drivelink::link;
constexpr uint8_t kPort = 0;
constexpr uint8_t kCdcIn = 0x82;
constexpr TickType_t kIoWait = 2;
constexpr int64_t kDisconnectMinUs = 30'000;
auto* const usb_device = reinterpret_cast<volatile USB_OTG_DeviceTypeDef*>(
    USB1_OTG_HS_PERIPH_BASE + USB_OTG_DEVICE_BASE);
auto* const usb_pcgcctl = reinterpret_cast<volatile uint32_t*>(
    USB1_OTG_HS_PERIPH_BASE + USB_OTG_PCGCCTL_BASE);

bool resetUsbPeripheral()
{
    PWR->CR3 |= PWR_CR3_USB33DEN;
    const auto start = core_os::nowUs();
    while ((PWR->CR3 & PWR_CR3_USB33RDY) == 0) {
        if (core_os::nowUs() - start > 100'000) {
            return false;
        }
    }
    LL_AHB1_GRP1_EnableClock(LL_AHB1_GRP1_PERIPH_USB1OTGHS);
    (void)RCC->AHB1ENR;
    *usb_pcgcctl &= ~(USB_OTG_PCGCCTL_STOPCLK | USB_OTG_PCGCCTL_GATECLK | USB_OTG_PCGCCTL_PHYSUSP);
    __DSB();
    RCC->AHB1RSTR |= RCC_AHB1RSTR_USB1OTGHSRST;
    (void)RCC->AHB1RSTR;
    RCC->AHB1RSTR &= ~RCC_AHB1RSTR_USB1OTGHSRST;
    (void)RCC->AHB1RSTR;
    NVIC_ClearPendingIRQ(OTG_HS_IRQn);
    NVIC_SetPriority(OTG_HS_IRQn, configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY);
    return true;
}

bool configureUsb()
{
    LL_AHB4_GRP1_EnableClock(LL_AHB4_GRP1_PERIPH_GPIOA);
    (void)RCC->AHB4ENR;
    for (const auto pin : {LL_GPIO_PIN_11, LL_GPIO_PIN_12}) {
        LL_GPIO_SetAFPin_8_15(GPIOA, pin, LL_GPIO_AF_10);
        LL_GPIO_SetPinSpeed(GPIOA, pin, LL_GPIO_SPEED_FREQ_VERY_HIGH);
        LL_GPIO_SetPinPull(GPIOA, pin, LL_GPIO_PULL_NO);
        LL_GPIO_SetPinMode(GPIOA, pin, LL_GPIO_MODE_ALTERNATE);
    }
    return resetUsbPeripheral();
}

class UsbCdc final : public ByteTransport {
public:
    bool start(const target_stm32h723::UsbCdcConfig& config);
    ~UsbCdc() override;

    Connection connection() const override { return m_lifecycle.connection(); }
    bool isOpen(Connection token) const override { return m_lifecycle.isOpen(token); }
    ReceiveEvent waitForReceive(uint32_t timeout_ms) override;
    size_t read(std::span<uint8_t> bytes) override { return readFor(connection(), bytes); }
    bool write(std::span<const uint8_t> bytes) override
    {
        return writeFor(connection(), bytes) == WriteStatus::Accepted;
    }
    size_t readFor(Connection token, std::span<uint8_t> bytes) override;
    WriteStatus writeFor(Connection token, std::span<const uint8_t> bytes) override;
    Result drain(uint32_t timeout_ms) override;
    void setTxReadyCallback(TxReadyCallback cb, void* ctx) override;

    void onDcdEventBefore(uint8_t event_id, bool in_isr);
    void onDcdEventAfter(uint8_t event_id, bool queued, bool in_isr);
    void onBusResetIrq(stm32_usb::LossReason reason, bool in_isr);
    void onSuspendIrq(bool hardware_addressed, bool in_isr);
    void onMounted(bool has_hw_addr);
    void onUnmounted();
    void onSuspendTask(bool has_hw_addr);
    void onResumeTask();
    void noteEventHook();
    uint32_t eventHookCount() const { return m_event_hook_count.load(std::memory_order_relaxed); }

    void wakeFromEvent(bool in_isr);
    void wakeRx() { xSemaphoreGive(m_rx_event); }
    void notifyTxReady();
    uint32_t stackFreeBytes() const { return m_task.stackHighWaterMark(); }
    target_stm32h723::UsbCdcStats stats() const;

private:
    bool open(Connection token) const { return m_lifecycle.isOpen(token); }
    void onQueueOverflowIrq(bool in_isr);
    void performRestart();
    void run();

    stm32_usb::UsbLifecycle m_lifecycle;
    rtos_util::TimedMutex m_io;
    rtos_util::RecursiveMutex m_tx_cb_mutex;
    TxReadyCallback m_tx_ready_cb = nullptr;
    void* m_tx_ready_ctx = nullptr;
    StaticSemaphore_t m_usb_storage{};
    StaticSemaphore_t m_rx_storage{};
    SemaphoreHandle_t m_usb_event = xSemaphoreCreateBinaryStatic(&m_usb_storage);
    SemaphoreHandle_t m_rx_event = xSemaphoreCreateBinaryStatic(&m_rx_storage);
    rtos_util::StoppableTask m_task;

    std::atomic<uint32_t> m_event_hook_count{0};
    std::atomic<uint32_t> m_progress{0};
    stm32_usb::RecoveryProgress m_recovery_progress;
    std::atomic<uint32_t> m_restarts_attempted{0};
    std::atomic<uint32_t> m_restarts_failed{0};
    std::atomic<uint32_t> m_last_restart_us{0};
    std::atomic<uint32_t> m_max_restart_us{0};
    std::atomic<uint32_t> m_bus_resets{0};
    std::atomic<uint32_t> m_suspends{0};
    std::atomic<uint32_t> m_queue_overflows{0};
};

UsbCdc* owner = nullptr;
const tusb_rhport_init_t kUsbInit{.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_FULL};

bool UsbCdc::start(const target_stm32h723::UsbCdcConfig& config)
{
    if (owner || !configureUsb()) {
        return false;
    }
    m_lifecycle.setLossCallback(config.loss_callback, config.loss_ctx);
    owner = this;
    if (!tusb_init(kPort, &kUsbInit) ||
        m_task.start("usb_cdc", 3072, stm32_core_os::priority::kUsb, [this] { run(); }) != 0) {
        return false;
    }
    return true;
}

UsbCdc::~UsbCdc()
{
    m_task.stop();
    setTxReadyCallback(nullptr, nullptr);
    if (owner == this) {
        NVIC_DisableIRQ(OTG_HS_IRQn);
        (void)tusb_deinit(kPort);
        owner = nullptr;
    }
    vSemaphoreDelete(m_usb_event);
    vSemaphoreDelete(m_rx_event);
}

void UsbCdc::setTxReadyCallback(TxReadyCallback cb, void* ctx)
{
    std::lock_guard lock(m_tx_cb_mutex);
    m_tx_ready_cb = cb;
    m_tx_ready_ctx = ctx;
}

void UsbCdc::notifyTxReady()
{
    std::lock_guard lock(m_tx_cb_mutex);
    if (m_tx_ready_cb != nullptr) {
        m_tx_ready_cb(m_tx_ready_ctx);
    }
}

void UsbCdc::wakeFromEvent(bool in_isr)
{
    if (in_isr) {
        BaseType_t wake = pdFALSE;
        xSemaphoreGiveFromISR(m_usb_event, &wake);
        portYIELD_FROM_ISR(wake);
    } else {
        xSemaphoreGive(m_usb_event);
    }
}

void UsbCdc::noteEventHook()
{
    m_event_hook_count.fetch_add(1u, std::memory_order_relaxed);
}

void UsbCdc::onBusResetIrq(stm32_usb::LossReason reason, bool in_isr)
{
    if (m_lifecycle.onBusReset(in_isr, reason)) {
        m_bus_resets.fetch_add(1u, std::memory_order_relaxed);
    }
}

void UsbCdc::onSuspendIrq(bool hardware_addressed, bool in_isr)
{
    bool newly_requested = false;
    if (m_lifecycle.onSuspend(hardware_addressed, in_isr, &newly_requested) ==
        stm32_usb::SuspendAction::DisconnectAndRestart) {
        if (newly_requested) {
            m_suspends.fetch_add(1u, std::memory_order_relaxed);
        }
        // Remove the pull-up immediately before the host can resume a suspended
        // endpoint owning a packet from the old session.
        usb_device->DCTL = usb_device->DCTL | USB_OTG_DCTL_SDIS;
        wakeFromEvent(in_isr);
    }
}

void UsbCdc::onQueueOverflowIrq(bool in_isr)
{
    m_queue_overflows.fetch_add(1u, std::memory_order_relaxed);
    (void)m_lifecycle.onEventQueueOverflow(in_isr);
    usb_device->DCTL = usb_device->DCTL | USB_OTG_DCTL_SDIS;
    wakeFromEvent(in_isr);
}

void UsbCdc::onDcdEventBefore(uint8_t event_id, bool in_isr)
{
    switch (event_id) {
    case DCD_EVENT_BUS_RESET:
        onBusResetIrq(stm32_usb::LossReason::BusReset, in_isr);
        break;
    case DCD_EVENT_UNPLUGGED:
        onBusResetIrq(stm32_usb::LossReason::Unplugged, in_isr);
        break;
    case DCD_EVENT_SUSPEND:
        onSuspendIrq((usb_device->DCFG & USB_OTG_DCFG_DAD) != 0, in_isr);
        break;
    case DCD_EVENT_RESUME:
        m_lifecycle.onResume(in_isr);
        break;
    case DCD_EVENT_SETUP_RECEIVED:
    case DCD_EVENT_XFER_COMPLETE:
        m_lifecycle.onControlActivity(in_isr);
        break;
    default:
        break;
    }
}

void UsbCdc::onDcdEventAfter(uint8_t event_id, bool queued, bool in_isr)
{
    if (!queued && (event_id == DCD_EVENT_BUS_RESET ||
                    event_id == DCD_EVENT_UNPLUGGED ||
                    event_id == DCD_EVENT_SETUP_RECEIVED ||
                    event_id == DCD_EVENT_XFER_COMPLETE)) {
        onQueueOverflowIrq(in_isr);
    }
}

void UsbCdc::onMounted(bool has_hw_addr)
{
    m_lifecycle.onMounted(has_hw_addr);
}

void UsbCdc::onUnmounted()
{
    m_lifecycle.onUnmounted();
}

void UsbCdc::onSuspendTask(bool has_hw_addr)
{
    onSuspendIrq(has_hw_addr, false);
}

void UsbCdc::onResumeTask()
{
    m_lifecycle.onResume(false);
}

void UsbCdc::performRestart()
{
    const auto start_us = core_os::nowUs();
    m_recovery_progress.beginAttempt(start_us);
    m_restarts_attempted.fetch_add(1u, std::memory_order_relaxed);

    usb_device->DCTL = usb_device->DCTL | USB_OTG_DCTL_SDIS;
    NVIC_DisableIRQ(OTG_HS_IRQn);
    __DSB();
    __ISB();
    NVIC_ClearPendingIRQ(OTG_HS_IRQn);

    (void)tusb_deinit(kPort);
    const bool reset_ok = resetUsbPeripheral();
    m_io.unlock();

    // Enforce a minimum 30 ms disconnect interval independent of 10 ms tick phase.
    const int64_t disc_start = core_os::nowUs();
    if (reset_ok && m_recovery_progress.creditAttempt(disc_start)) {
        m_progress.fetch_add(1, std::memory_order_relaxed);
    }
    vTaskDelay(pdMS_TO_TICKS(30) + 1);
    while (!m_task.stopRequested() && (core_os::nowUs() - disc_start) < kDisconnectMinUs) {
        vTaskDelay(1);
    }

    bool init_ok = false;
    while (!m_task.stopRequested()) {
        if (m_io.tryLock(kIoWait)) {
            init_ok = reset_ok && tusb_init(kPort, &kUsbInit);
            if (init_ok && !m_task.stopRequested()) {
                m_lifecycle.completeRestart(true);
            }
            m_io.unlock();
            break;
        }
    }

    const auto elapsed_us = static_cast<uint32_t>(core_os::nowUs() - start_us);
    m_last_restart_us.store(elapsed_us, std::memory_order_relaxed);
    uint32_t prev_max = m_max_restart_us.load(std::memory_order_relaxed);
    while (elapsed_us > prev_max &&
           !m_max_restart_us.compare_exchange_weak(prev_max, elapsed_us, std::memory_order_relaxed)) {
    }

    if (m_task.stopRequested()) {
        m_lifecycle.completeRestart(false);
        return;
    }
    if (init_ok && m_recovery_progress.creditAttempt(core_os::nowUs())) {
        m_progress.fetch_add(1, std::memory_order_relaxed);
    }

    if (!init_ok) {
        m_restarts_failed.fetch_add(1u, std::memory_order_relaxed);
        m_lifecycle.completeRestart(false);
        vTaskDelay(pdMS_TO_TICKS(50));
        wakeFromEvent(false);
        return;
    }

    if (m_lifecycle.restartPending()) {
        wakeFromEvent(false);
    }
    notifyTxReady();
}

void UsbCdc::run()
{
    uint32_t last_seen_gen = m_lifecycle.generation();
    while (!m_task.stopRequested()) {
        (void)xSemaphoreTake(m_usb_event, pdMS_TO_TICKS(20));
        if (!m_io.tryLock(kIoWait)) {
            continue;
        }
        if (m_lifecycle.beginRestart()) {
            performRestart();
            last_seen_gen = m_lifecycle.generation();
            wakeRx();
            continue;
        }
        tud_task_ext(0, false);
        if (m_lifecycle.beginRestart()) {
            performRestart();
            last_seen_gen = m_lifecycle.generation();
            wakeRx();
            continue;
        }
        const bool has_hw_addr = (usb_device->DCFG & USB_OTG_DCFG_DAD) != 0;
        (void)m_lifecycle.tryPublish(tud_cdc_ready(), has_hw_addr);
        m_io.unlock();
        if (m_recovery_progress.servicePass(core_os::nowUs())) {
            m_progress.fetch_add(1, std::memory_order_relaxed);
        }

        const uint32_t current_gen = m_lifecycle.generation();
        if (current_gen != last_seen_gen) {
            last_seen_gen = current_gen;
            notifyTxReady();
        }
        wakeRx();
    }
}

ReceiveEvent UsbCdc::waitForReceive(uint32_t timeout_ms)
{
    (void)xSemaphoreTake(m_rx_event, pdMS_TO_TICKS(timeout_ms));
    return ReceiveEvent::Wake;
}

size_t UsbCdc::readFor(Connection token, std::span<uint8_t> bytes)
{
    if (!open(token) || !m_io.tryLock(kIoWait)) {
        return 0;
    }
    const size_t count = open(token) ? tud_cdc_read(bytes.data(), bytes.size()) : 0;
    m_io.unlock();
    return open(token) ? count : 0;
}

WriteStatus UsbCdc::writeFor(Connection token, std::span<const uint8_t> bytes)
{
    if (!open(token)) {
        return WriteStatus::Invalidated;
    }
    if (!m_io.tryLock(kIoWait)) {
        return open(token) ? WriteStatus::WouldBlock : WriteStatus::Invalidated;
    }
    WriteStatus status = WriteStatus::Invalidated;
    if (open(token)) {
        if (!tud_cdc_ready()) {
            status = WriteStatus::Invalidated;
        } else if (bytes.size() > CFG_TUD_CDC_TX_BUFSIZE) {
            status = WriteStatus::Failed;
        } else if (tud_cdc_write_available() < bytes.size()) {
            status = WriteStatus::WouldBlock;
        } else {
            const size_t wrote = tud_cdc_write(bytes.data(), bytes.size());
            if (wrote == bytes.size()) {
                (void)tud_cdc_write_flush();
                status = open(token) ? WriteStatus::Accepted : WriteStatus::Invalidated;
            } else {
                status = WriteStatus::WouldBlock;
            }
        }
    }
    m_io.unlock();
    return status;
}

Result UsbCdc::drain(uint32_t timeout_ms)
{
    const auto token = connection();
    const auto start = xTaskGetTickCount();
    while (open(token)) {
        if (m_io.tryLock()) {
            const bool idle = open(token) &&
                              tud_cdc_write_available() == CFG_TUD_CDC_TX_BUFSIZE &&
                              !usbd_edpt_busy(kPort, kCdcIn);
            m_io.unlock();
            if (idle && open(token)) {
                return Result::Ok;
            }
        }
        if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(timeout_ms)) {
            return Result::Timeout;
        }
        vTaskDelay(1);
    }
    return Result::Io;
}

target_stm32h723::UsbCdcStats UsbCdc::stats() const
{
    return {
        .progress = m_progress.load(std::memory_order_relaxed),
        .restarts_attempted = m_restarts_attempted.load(std::memory_order_relaxed),
        .restarts_failed = m_restarts_failed.load(std::memory_order_relaxed),
        .last_restart_us = m_last_restart_us.load(std::memory_order_relaxed),
        .max_restart_us = m_max_restart_us.load(std::memory_order_relaxed),
        .bus_resets = m_bus_resets.load(std::memory_order_relaxed),
        .suspends = m_suspends.load(std::memory_order_relaxed),
        .queue_overflows = m_queue_overflows.load(std::memory_order_relaxed),
        .lifecycle_state = m_lifecycle.state(),
    };
}

} // namespace

std::unique_ptr<ByteTransport> target_stm32h723::startUsbCdc(const UsbCdcConfig& config)
{
    (void)core_os::deviceIdentity();
    auto usb = std::make_unique<UsbCdc>();
    return usb->start(config) ? std::move(usb) : nullptr;
}

uint32_t target_stm32h723::usbStackFreeBytes()
{
    return owner ? owner->stackFreeBytes() : 0;
}

target_stm32h723::UsbCdcStats target_stm32h723::usbCdcStats()
{
    return owner ? owner->stats() : UsbCdcStats{};
}

extern "C" void OTG_HS_IRQHandler()
{
    const bool before_addr = (usb_device->DCFG & USB_OTG_DCFG_DAD) != 0;
    const auto pending = USB1_OTG_HS->GINTSTS & USB1_OTG_HS->GINTMSK;
    if (owner) {
        if ((pending & (USB_OTG_GINTSTS_USBRST | USB_OTG_GINTSTS_DISCINT)) != 0) {
            owner->onBusResetIrq(stm32_usb::LossReason::BusReset, true);
        } else if ((pending & USB_OTG_GINTSTS_USBSUSP) != 0) {
            owner->onSuspendIrq(before_addr, true);
        }
    }
    tusb_int_handler(kPort, true);
    if (owner) {
        const bool after_addr = (usb_device->DCFG & USB_OTG_DCFG_DAD) != 0;
        if (before_addr && !after_addr) {
            owner->onBusResetIrq(stm32_usb::LossReason::BusReset, true);
        }
    }
}

extern "C" void __real_dcd_event_handler(const dcd_event_t* event, bool in_isr);

extern "C" void __wrap_dcd_event_handler(const dcd_event_t* event, bool in_isr)
{
    if (owner && event != nullptr) {
        owner->onDcdEventBefore(event->event_id, in_isr);
    }
    const uint32_t hooks_before = owner ? owner->eventHookCount() : 0u;
    __real_dcd_event_handler(event, in_isr);
    if (owner && event != nullptr) {
        const bool queued = owner->eventHookCount() != hooks_before;
        owner->onDcdEventAfter(event->event_id, queued, in_isr);
    }
}

extern "C" void tud_event_hook_cb(uint8_t, uint32_t, bool in_isr)
{
    if (owner) {
        owner->noteEventHook();
        owner->wakeFromEvent(in_isr);
    }
}

extern "C" void tud_mount_cb()
{
    if (owner) {
        owner->onMounted((usb_device->DCFG & USB_OTG_DCFG_DAD) != 0);
    }
}

extern "C" void tud_umount_cb()
{
    if (owner) {
        owner->onUnmounted();
    }
}

extern "C" void tud_suspend_cb(bool /*remote_wakeup_en*/)
{
    if (owner) {
        owner->onSuspendTask((usb_device->DCFG & USB_OTG_DCFG_DAD) != 0);
    }
}

extern "C" void tud_resume_cb()
{
    if (owner) {
        owner->onResumeTask();
    }
}

extern "C" void tud_cdc_rx_cb(uint8_t)
{
    if (owner) {
        owner->wakeRx();
    }
}

extern "C" void tud_cdc_tx_complete_cb(uint8_t)
{
    if (owner) {
        owner->notifyTxReady();
    }
}

extern "C" uint32_t tusb_time_millis_api()
{
    return static_cast<uint32_t>(core_os::nowUs() / 1000);
}
