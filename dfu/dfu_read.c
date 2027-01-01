// DU1 trial: can libusb open 0483:df11? Only reads: descriptors, DFU GETSTATUS and GETSTATE. No download, no erase.
#include <libusb.h>
#include <stdio.h>
int main(void)
{
    libusb_context *ctx; int r = libusb_init_context(&ctx, NULL, 0);
    if (r) { printf("init: %s\n", libusb_error_name(r)); return 1; }
    const struct libusb_version *v = libusb_get_version(); printf("libusb %d.%d.%d\n", v->major, v->minor, v->micro);
    libusb_device **list; ssize_t n = libusb_get_device_list(ctx, &list); int found = 0, bad = 0;
    for (ssize_t i = 0; i < n; ++i) {
        struct libusb_device_descriptor d; libusb_get_device_descriptor(list[i], &d);
        if (d.idVendor != 0x0483 || d.idProduct != 0xdf11) { continue; }
        ++found; printf("0483:df11 bcdDevice %04x\n", d.bcdDevice);
        libusb_device_handle *h; r = libusb_open(list[i], &h); printf("open: %s\n", r ? libusb_error_name(r) : "ok");
        if (r) { ++bad; continue; }
        unsigned char s[256];
        if (libusb_get_string_descriptor_ascii(h, d.iSerialNumber, s, sizeof s) > 0) { printf("serial: %s\n", s); }
        struct libusb_config_descriptor *c; r = libusb_get_active_config_descriptor(list[i], &c);
        if (r) { printf("config: %s\n", libusb_error_name(r)); ++bad; libusb_close(h); continue; }
        for (int a = 0; a < c->interface[0].num_altsetting; ++a) {
            if (libusb_get_string_descriptor_ascii(h, c->interface[0].altsetting[a].iInterface, s, sizeof s) > 0) { printf("alt %d: %s\n", a, s); }
        }
        r = libusb_claim_interface(h, 0); printf("claim: %s\n", r ? libusb_error_name(r) : "ok");
        if (!r) {
            r = libusb_control_transfer(h, 0xA1, 3, 0, 0, s, 6, 1000);
            if (r == 6) { printf("GETSTATUS: status %u, poll %u ms, state %u\n", s[0], s[1] | s[2] << 8 | s[3] << 16, s[4]); } else { printf("GETSTATUS: %d\n", r); ++bad; }
            r = libusb_control_transfer(h, 0xA1, 5, 0, 0, s, 1, 1000); printf("GETSTATE: %d, state %u\n", r, s[0]);
            libusb_release_interface(h, 0);
        } else { ++bad; }
        libusb_free_config_descriptor(c); libusb_close(h);
    }
    libusb_free_device_list(list, 1); libusb_exit(ctx); printf("%d found, %d with a problem\n", found, bad);
    return !found || bad;
}
