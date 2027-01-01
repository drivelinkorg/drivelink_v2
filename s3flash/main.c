// DU1 trial, thrown away: write the parts of an ESP32-S3 image with esp-serial-flasher.
// s3flash PORT [--baud N] [--rom] [--reset] [--erase] [--info] [--cut OFFSET BYTES] (ADDR FILE)...
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_loader.h"
#ifdef _WIN32
#include "win_port.h"
#else
#include "linux_port.h"
#endif

static double now(void) { struct timespec t; timespec_get(&t, TIME_UTC); return (double)t.tv_sec + (double)t.tv_nsec / 1e9; }

#define CHECK(call) do { esp_loader_error_t e_ = (call); if (e_ != ESP_LOADER_SUCCESS) { printf("FAILED %s: %d\n", #call, (int)e_); esp_loader_deinit(&loader); return 2; } } while (0)

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) { puts("PORT needed"); return 1; }
    uint32_t baud = 0, cut_at = 0, cut_bytes = 0, block = 0;
    bool rom = false, reset = false, erase = false, info = false, cut = false;
    const char *parts[32]; int n = 0;
    for (int i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "--baud")) { baud = strtoul(argv[++i], NULL, 0); }
        else if (!strcmp(argv[i], "--block")) { block = strtoul(argv[++i], NULL, 0); }
        else if (!strcmp(argv[i], "--rom")) { rom = true; }
        else if (!strcmp(argv[i], "--reset")) { reset = true; }
        else if (!strcmp(argv[i], "--erase")) { erase = true; }
        else if (!strcmp(argv[i], "--info")) { info = true; }
        else if (!strcmp(argv[i], "--cut")) { cut = true; cut_at = strtoul(argv[++i], NULL, 0); cut_bytes = strtoul(argv[++i], NULL, 0); }
        else if (n < 32) { parts[n++] = argv[i]; }
    }
#ifdef _WIN32
    win_port_t port = {.port.ops = &win_uart_ops, .device = argv[1], .baudrate = 115200, .auto_reset = reset};
#else
    linux_port_t port = {.port.ops = &linux_uart_ops, .device = argv[1], .baudrate = 115200,
                         .gpio_mode = reset ? LINUX_GPIO_DTR_RTS : LINUX_GPIO_NONE};
#endif
    esp_loader_t loader;
    esp_loader_error_t e = esp_loader_init_serial(&loader, &port.port);
    if (e != ESP_LOADER_SUCCESS) { printf("FAILED open: %d\n", (int)e); return 2; }
    esp_loader_connect_args_t args = {.sync_timeout = 100, .trials = 50}; // QEMU notices an opened pty up to 1 s later
    double t = now();
    if (rom) { CHECK(esp_loader_connect(&loader, &args)); } else { CHECK(esp_loader_connect_with_stub(&loader, &args)); }
    printf("connected with the %s in %.2f s\n", rom ? "ROM loader" : "stub", now() - t);
    target_chip_t chip = esp_loader_get_target(&loader);
    printf("chip %d (%s)\n", (int)chip, chip == ESP32S3_CHIP ? "ESP32-S3" : "another");
    uint8_t mac[6]; uint32_t size = 0; uint16_t rev = 0; esp_loader_security_state_t sec;
    e = esp_loader_read_mac(&loader, mac);
    printf("mac: result %d %02x:%02x:%02x:%02x:%02x:%02x\n", (int)e, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    e = esp_loader_get_chip_revision(&loader, &rev); printf("revision: result %d %u\n", (int)e, rev);
    e = esp_loader_flash_detect_size(&loader, &size); printf("flash size: result %d %" PRIu32 "\n", (int)e, size);
    memset(&sec, 0, sizeof sec);
    e = esp_loader_get_security_state(&loader, &sec);
    printf("security: result %d encryption %d secure_boot_v2 %d secure_download %d\n", (int)e, sec.flash_encryption, sec.secure_boot_v2, sec.secure_download_mode);
    if (chip != ESP32S3_CHIP) { esp_loader_deinit(&loader); return 3; }
    if (baud) { CHECK(esp_loader_change_transmission_rate(&loader, baud)); printf("rate %" PRIu32 "\n", baud); }
    if (!block) { block = rom ? 0x400 : 0x4000; }
    if (erase) { t = now(); CHECK(esp_loader_flash_erase(&loader)); printf("full erase %.1f s\n", now() - t); }
    for (int i = 0; !info && i + 1 < n; i += 2) {
        uint32_t addr = strtoul(parts[i], NULL, 0);
        FILE *f = fopen(parts[i + 1], "rb");
        if (!f) { printf("no file %s\n", parts[i + 1]); return 1; }
        fseek(f, 0, SEEK_END); long len = ftell(f); rewind(f);
        uint32_t padded = ((uint32_t)len + 3U) & ~3U;
        uint8_t *data = malloc(padded); memset(data, 0xFF, padded);
        if (fread(data, 1, (size_t)len, f) != (size_t)len) { puts("read"); return 1; }
        fclose(f);
        esp_loader_flash_cfg_t cfg = {.offset = addr, .image_size = padded, .block_size = block};
        t = now();
        CHECK(esp_loader_flash_start(&loader, &cfg));
        for (uint32_t at = 0; at < padded; at += block) {
            if (cut && addr == cut_at && at >= cut_bytes) { printf("cut in 0x%" PRIx32 " after %" PRIu32 " bytes\n", addr, at); return 9; }
            uint32_t take = padded - at < block ? padded - at : block;
            CHECK(esp_loader_flash_write(&loader, &cfg, data + at, take));
        }
        CHECK(esp_loader_flash_finish(&loader, &cfg));
        printf("wrote 0x%" PRIx32 " %" PRIu32 " bytes, MD5 checked, %.1f s\n", addr, padded, now() - t);
        free(data);
    }
    if (reset) { esp_loader_reset_target(&loader); puts("reset"); }
    esp_loader_deinit(&loader);
    puts("done");
    return 0;
}
