# DU1 trial code

Throwaway programs of phase DU1 of the Distribution initiative (`plans/distribution/trials.md` on `main`). Never merged.
Delete this branch once DU5 and DU6 have merged.

| Folder | What | Used by |
|---|---|---|
| `s3flash/` | Writes the parts of an ESP32-S3 image with esp-serial-flasher 2.2.0, with a trial port for Windows | T-2, **B3** |
| `dfu/` | `winusb_assign` gives a device Windows' own WinUSB driver; `dfu_read` opens `0483:df11` with libusb and only reads | **B0, B1, B2** |
| `qemu/` | The flash, cut and OTA trials in the pinned QEMU, the count of ROM crashes, and the patch that lets the Linux port use TCP | T-2, T-3, later DU6 |
| `vdev/` | The patch and the script for the downgrade that drops the layout | T-4, later DU5 |
| `winget/` | The script that ran in Windows Sandbox | T-5 |

## Build on Windows

In an MSYS2 UCRT64 shell. `<esf>` is a clone of esp-serial-flasher at tag `v2.2.0`, `<libusb>` the unpacked `libusb-1.0.30.7z`.

```bash
cmake -S s3flash -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc -DFLASHER_DIR=<esf>
cmake --build build
gcc -O2 dfu/winusb_assign.c -o winusb_assign.exe -lsetupapi -lnewdev -lcfgmgr32
gcc -O2 -I<libusb>/include dfu/dfu_read.c -o dfu_read.exe <libusb>/MinGW64/static/libusb-1.0.a
```

## Use

```
s3flash COM3 --info --reset                                              # reads only
s3flash COM3 --reset --baud 921600 0x0 bootloader.bin 0x8000 partition-table.bin 0xf000 ota_data_initial.bin 0x20000 drivelink-app.bin
winusb_assign --list                                                     # the inbox driver, changes nothing
winusb_assign --show 0483 DF11                                           # driver and problem code, changes nothing
winusb_assign --assign 0483 DF11                                         # needs an administrator
dfu_read                                                                 # reads only
```

`s3flash --reset` moves EN and GPIO0 through RTS and DTR. `--erase` erases the settings too. It takes **any** ESP32-S3 on the port and no
bench lock: compare the MAC that `--info` shows with the inventory first. After an error it stops without a reset.
`winusb_assign --assign` takes every connected device with the ID: connect one board at a time.
