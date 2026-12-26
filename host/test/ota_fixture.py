"""Build structurally valid, non-executable ESP32-S3 and simulated aux images for vdev."""
import hashlib
import struct

SIM_MCU, SIM_SPI_BOARD, SIM_I2C_BOARD = 1, 0xF010, 0xF011  # mod_bus/src/sim/bus_sim.cpp


def ota_fixture(seed, version, data_bytes, *, board_id, hwcaps_hash, image='esp32s3'):
    segment_end = 32 + data_bytes
    digest_offset = (segment_end + 16) & ~15
    data = bytearray(digest_offset + 32)
    data[0] = 0xe9
    data[1] = 1
    data[12] = 9
    data[23] = 1
    struct.pack_into('<II', data, 24, 0x3c000020, data_bytes)
    struct.pack_into('<I', data, 32, 0xabcd5432)
    encoded_version = version.encode('ascii')
    data[48:48 + len(encoded_version)] = encoded_version
    data[80:92] = b'drivelink_v2'
    data[176:208] = bytes((seed + i) & 255 for i in range(32))

    # DriveLink app descriptor immediately after the ESP-IDF descriptor.
    # Format 2: 104 bytes, the last 16 the NUL-padded image name.
    data[288:298] = b'DLAPP\0\r\n\x02\x01'
    struct.pack_into('<HI', data, 298, board_id, hwcaps_hash)
    data[304:336] = data[48:80]
    data[336:344] = data[176:184]
    data[344:376] = data[176:208]
    data[376:392] = image.encode('ascii').ljust(16, b'\0')
    for i in range(392, segment_end):
        data[i] = (i + seed) & 255

    checksum = 0xef
    for value in data[32:segment_end]:
        checksum ^= value
    data[digest_offset - 1] = checksum
    data[digest_offset:] = hashlib.sha256(data[:digest_offset]).digest()
    return data


def aux_image(size, version, *, board=SIM_SPI_BOARD, name='sim_spi'):
    """`size` bytes with an app descriptor (protocol/include/drivelink/protocol/app_descriptor.hpp) at 512."""
    image = bytearray((i * 7 + i // 251) & 255 for i in range(size))
    elf = hashlib.sha256(image[:64]).digest()
    descriptor = (b'DLAPP\0\r\n' + struct.pack('<BBHI', 2, SIM_MCU, board, 0) + version.encode().ljust(32, b'\0')
                  + elf[:8] + elf + name.encode().ljust(16, b'\0'))
    image[512:512 + len(descriptor)] = descriptor
    return bytes(image)
