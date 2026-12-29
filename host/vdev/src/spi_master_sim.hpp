#pragma once

// vdev's SPI buses (README.md, "Simulated SPI auxes"): every chip select of bus.spi has an aux, on the aux board that
// goes with the main's: esp32s3_aux_devkit_spi with an S3, weact_blackpill_f411_aux_spi with an
// H723. The plant and the scenario actions reach it by unit and slot.
#include <cstddef>
#include <cstdint>

#include "bus_sim.hpp"

namespace vdev::spi {

inline constexpr uint8_t kMaxUnits = 6; ///< by number: the S3's 2 and 3, the H723's 1 to 4 (5 has no pins there)
inline constexpr uint8_t kSlots = 4;

/// `spi-unplug UNIT SLOT`, `spi-replug UNIT SLOT`: without an aux the bus reads zeros; a replugged one starts
/// afresh. Works before a layout has the bus, and is kept across a reboot. False for a unit or slot that the
/// board doesn't have.
bool plugAux(unsigned unit, unsigned slot, bool plugged);
/// `spi-unplug all`, `spi-replug all`: every aux of the board.
void plugEveryAux(bool plugged);

/// As mod_bus::sim's simChannel() and setSimEncoder(), for the aux on a chip select. Not from a loop.
bool simChannel(uint8_t unit, uint8_t slot, uint8_t channel, mod_bus::sim::SimChannelState &state);
bool setSimEncoder(uint8_t unit, uint8_t slot, uint8_t channel, int32_t count);

} // namespace vdev::spi
