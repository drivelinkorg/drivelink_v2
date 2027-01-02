---
title: The ESP32-S3 aux images with the DriveLink descriptor start and link
boards: esp32s3, s3-aux
phase: distribution:DU12
---

DU2 added the descriptor to the three S3 aux images: data in the first image segment, and no other change to the code
(distribution/D-31). No board has started such an image yet. When this has passed, the packages become public: remove
`not_public` from the aux images in `tools/package_fw.py` (distribution/D-37).

## Run

1. Flash each package of `build/firmware-s3aux/` as its `README.txt` says: `s3aux_spi`, `s3aux_i2c` and
   `s3aux_i2c_100khz`, with the aux wired to a main on that bus.
2. Read the console at start, then the state of `link.aux` on the main.
3. Offer the file of an aux image to the S3 main with `drivelink-cli ota-upload`.

## Pass

- Each image starts, prints its board and version, and its build ID is the one in the file.
- The link reaches the cyclic state on each bus, with no version or board error.
- The CLI refuses the aux image for its board before it sends anything.
