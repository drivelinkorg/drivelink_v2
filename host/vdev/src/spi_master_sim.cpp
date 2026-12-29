// vdev's SPI master behind bus.spi. No model yet: every open fails.
#include "bus_master/spi.hpp"

#include "board_models.hpp"

namespace bus_master {

struct SpiMaster::Slot {};

const size_t SpiMaster::kHeapBytes = 0;
SpiMaster::SpiMaster() = default;
SpiMaster::~SpiMaster() { (void)close(); }

core_os::Err SpiMaster::open(uint8_t, uint8_t, uint8_t, uint8_t, size_t, uint32_t)
{
    return vdev::models::errors().invalid_arg;
}

core_os::Err SpiMaster::add(size_t, uint8_t, uint8_t) { return vdev::models::errors().invalid_arg; }
unsigned SpiMaster::close() { return 0; }
uint32_t SpiMaster::dmaErrors() const { return 0; }

bool SpiMaster::queue(size_t, std::span<const uint8_t>, core_os::Err &error, uint32_t)
{
    error = vdev::models::errors().invalid_arg;
    return false;
}

SpiCompletion SpiMaster::poll(size_t) { return {}; }

} // namespace bus_master
