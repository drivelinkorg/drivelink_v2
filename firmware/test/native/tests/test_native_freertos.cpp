// The FreeRTOS calls of the native build (rtos_util/backend/native/freertos), which carry the
// device's diagnostics backend in vdev and in this program.

#include "doctest.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <thread>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "rtos_native/device_clock.hpp"
#include "stoppable_task.hpp"
#include "tick_util.hpp"

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

constexpr auto kHangGuard = 10s;
/// Longer than the hang guard, so a wait that only its timeout ends fails the case.
constexpr TickType_t kLongWait = rtos_util::msToTicksCeil(60000);

struct Item {
    uint32_t value = 0;
    uint8_t tag = 0;
    bool operator==(const Item &) const = default;
};

template <size_t Length>
struct TestQueue {
    StaticQueue_t state;
    std::array<uint8_t, Length * sizeof(Item)> storage{};
    QueueHandle_t handle = xQueueCreateStatic(Length, sizeof(Item), storage.data(), &state);

    bool send(uint32_t value)
    {
        const Item item{value, static_cast<uint8_t>(value + 1U)};
        return xQueueSend(handle, &item, 0) == pdTRUE;
    }
    /// The value received, or 0 from an empty queue.
    uint32_t receive()
    {
        Item item;
        if (xQueueReceive(handle, &item, 0) != pdTRUE) { return 0; }
        CHECK(item.tag == static_cast<uint8_t>(item.value + 1U));
        return item.value;
    }
};

/// Start `body` on a task of its own.
void start(rtos_util::StoppableTask &task, rtos_util::StoppableTask::Body body)
{
    REQUIRE(task.start("test", 4096, 5, std::move(body)) == 0);
}

} // namespace

TEST_CASE("Native FreeRTOS queue: items come out in order, also over the end of the storage")
{
    TestQueue<3> q;
    uint32_t next_in = 1, next_out = 1;
    // Two in and two out move the first item through every place of the storage.
    for (int round = 0; round < 6; ++round) {
        CAPTURE(round);
        CHECK(q.send(next_in++));
        CHECK(q.send(next_in++));
        CHECK(q.receive() == next_out++);
        CHECK(q.receive() == next_out++);
    }
    CHECK(q.receive() == 0);
}

TEST_CASE("Native FreeRTOS queue: a peek leaves the item in its place")
{
    TestQueue<2> q;
    REQUIRE(q.send(7));
    REQUIRE(q.send(8));
    for (int i = 0; i < 2; ++i) {
        Item item;
        CHECK(xQueuePeek(q.handle, &item, 0) == pdTRUE);
        CHECK(item == Item{7, 8});
    }
    CHECK_FALSE(q.send(9)); // both are still there
    CHECK(q.receive() == 7);
    CHECK(q.receive() == 8);
}

TEST_CASE("Native FreeRTOS queue: a full one refuses and an empty one gives nothing")
{
    TestQueue<2> q;
    Item untouched{5, 5};
    CHECK(xQueuePeek(q.handle, &untouched, 0) == pdFALSE);
    CHECK(xQueueReceive(q.handle, &untouched, 0) == pdFALSE);
    CHECK(untouched == Item{5, 5});
    CHECK(q.send(1));
    CHECK(q.send(2));
    CHECK_FALSE(q.send(3));
    CHECK(q.receive() == 1);
    CHECK(q.send(4));
    CHECK(q.receive() == 2);
    CHECK(q.receive() == 4);
    CHECK(q.receive() == 0);
}

TEST_CASE("Native FreeRTOS task: a notification ends a wait, whether it comes before or during it")
{
    for (const bool before : {true, false}) {
        CAPTURE(before);
        std::promise<void> notified;
        std::promise<void> waits;
        std::promise<uint32_t> taken;
        auto result = taken.get_future();
        rtos_util::StoppableTask task; // last, so that it ends first
        start(task, [&, ready = notified.get_future().share()] {
            if (before) { ready.wait(); }
            waits.set_value();
            taken.set_value(ulTaskNotifyTake(pdTRUE, kLongWait));
        });
        if (!before) {
            // Most likely in the wait by then. If not, this is the other case again.
            REQUIRE(waits.get_future().wait_for(kHangGuard) == std::future_status::ready);
            std::this_thread::sleep_for(20ms);
        }
        task.notify();
        notified.set_value();
        REQUIRE(result.wait_for(kHangGuard) == std::future_status::ready);
        CHECK(result.get() == 1);
    }
}

TEST_CASE("Native FreeRTOS task: a wait without a notification lasts its ticks, and so does a delay")
{
    struct Seen {
        uint32_t first, second;
        Clock::duration waited, delayed;
    };
    std::promise<Seen> done;
    auto result = done.get_future();
    std::atomic<bool> end_other{false};
    rtos_util::StoppableTask other; // whose notification doesn't count for `task`
    rtos_util::StoppableTask task;
    start(other, [&] {
        while (!end_other.load()) { std::this_thread::sleep_for(1ms); }
    });
    task.notify(); // before the start: it doesn't count either
    start(task, [&] {
        other.notify();
        Seen seen{};
        auto from = Clock::now();
        seen.first = ulTaskNotifyTake(pdTRUE, 3);
        seen.waited = Clock::now() - from;
        from = Clock::now();
        vTaskDelay(2);
        seen.delayed = Clock::now() - from;
        task.notify();
        (void)ulTaskNotifyTake(pdTRUE, kLongWait);
        seen.second = ulTaskNotifyTake(pdTRUE, 1); // the one notification is used up
        done.set_value(seen);
    });
    const auto ended = result.wait_for(kHangGuard);
    end_other.store(true);
    REQUIRE(ended == std::future_status::ready);
    const auto seen = result.get();
    CHECK(seen.first == 0);
    CHECK(seen.second == 0);
    CHECK(seen.waited >= 30ms);
    CHECK(seen.delayed > 10ms); // two ticks are more than one period, on FreeRTOS too
}

TEST_CASE("Native FreeRTOS task: stop() ends a wait")
{
    std::promise<void> waits;
    rtos_util::StoppableTask task;
    start(task, [&] {
        waits.set_value();
        while (!task.stopRequested()) { (void)ulTaskNotifyTake(pdTRUE, kLongWait); }
    });
    REQUIRE(waits.get_future().wait_for(kHangGuard) == std::future_status::ready);
    auto stopped = std::async(std::launch::async, [&] { task.stop(); });
    CHECK(stopped.wait_for(kHangGuard) == std::future_status::ready);
}

TEST_CASE("Native FreeRTOS task: vTaskDelay and ulTaskNotifyTake wait in device time")
{
    struct ClockWaits {
        ClockWaits() { rtos_util::native::setClockWaits(true); }
        ~ClockWaits() { rtos_util::native::setClockWaits(false); }
    };
    struct Holder {
        rtos_util::native::ClockHolder holder;
        bool active = true;
        Holder() { rtos_util::native::startHolder(holder, 5'000, true); }
        void release()
        {
            if (active) {
                active = false;
                rtos_util::native::stopHolder(holder);
            }
        }
        ~Holder() { release(); }
    };
    const ClockWaits waits;
    Holder holder;
    std::atomic<int> ended{0};
    std::promise<void> delay_done, notify_done;
    auto delay_future = delay_done.get_future();
    auto notify_future = notify_done.get_future();
    rtos_util::StoppableTask delay_task, notify_task;
    start(delay_task, [&] {
        vTaskDelay(3);
        ++ended;
        delay_done.set_value();
    });
    start(notify_task, [&] {
        CHECK(ulTaskNotifyTake(pdTRUE, 3) == 0U);
        ++ended;
        notify_done.set_value();
    });
    std::this_thread::sleep_for(80ms);
    CHECK(ended.load() == 0);
    holder.release();
    REQUIRE(delay_future.wait_for(kHangGuard) == std::future_status::ready);
    REQUIRE(notify_future.wait_for(kHangGuard) == std::future_status::ready);
    delay_task.stop();
    notify_task.stop();
    CHECK(ended.load() == 2);
}
