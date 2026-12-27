---
title: Powered servo on an aux
boards: esp32s3, s3-aux
needs: servo
phase: aux_controller:12
---

## Run

A servo on its own supply on the aux's servo output, on SPI and on I2C: command
it, then disarm, and let the watchdog trip.

## Pass

The horn stops or parks as configured after DISARM and after the watchdog, on both
buses.
