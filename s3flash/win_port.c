// DU1 trial: a Windows port for esp-serial-flasher. DTR and RTS stay off at open, as in libdrivelink, and only
// enter_bootloader and reset_target move them.
#include "win_port.h"
#include <stddef.h>
#include <stdio.h>
#include <windows.h>
#include "esp_loader.h"

static win_port_t *self(esp_loader_port_t *port) { return container_of(port, win_port_t, port); }

static esp_loader_error_t set_rate(win_port_t *p, uint32_t rate)
{
    DCB dcb = {.DCBlength = sizeof dcb};
    if (!GetCommState(p->_handle, &dcb)) { return ESP_LOADER_ERROR_FAIL; }
    dcb.BaudRate = rate; dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT; dcb.fBinary = TRUE;
    dcb.fDtrControl = DTR_CONTROL_DISABLE; dcb.fRtsControl = RTS_CONTROL_DISABLE;
    dcb.fOutxCtsFlow = dcb.fOutxDsrFlow = dcb.fOutX = dcb.fInX = dcb.fNull = dcb.fAbortOnError = FALSE;
    return SetCommState(p->_handle, &dcb) ? ESP_LOADER_SUCCESS : ESP_LOADER_ERROR_FAIL;
}
static esp_loader_error_t port_init(esp_loader_port_t *port)
{
    win_port_t *p = self(port);
    char path[64]; snprintf(path, sizeof path, "\\\\.\\%s", p->device);
    p->_handle = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (p->_handle == INVALID_HANDLE_VALUE) { printf("open %s: error %lu\n", p->device, GetLastError()); return ESP_LOADER_ERROR_FAIL; }
    SetupComm(p->_handle, 65536, 65536);
    return set_rate(p, p->baudrate);
}
static void port_deinit(esp_loader_port_t *port) { CloseHandle(self(port)->_handle); }
static void delay(esp_loader_port_t *port, uint32_t ms) { (void)port; Sleep(ms); }
static void start_timer(esp_loader_port_t *port, uint32_t ms) { self(port)->_deadline = GetTickCount64() + ms; }
static uint32_t remaining(esp_loader_port_t *port)
{
    const uint64_t t = GetTickCount64(), end = self(port)->_deadline;
    return end > t ? (uint32_t)(end - t) : 0;
}
static esp_loader_error_t port_write(esp_loader_port_t *port, const uint8_t *data, uint16_t size, uint32_t timeout)
{
    win_port_t *p = self(port);
    COMMTIMEOUTS limits = {MAXDWORD, MAXDWORD, 1, 0, timeout ? timeout : 1};
    SetCommTimeouts(p->_handle, &limits);
    DWORD done = 0;
    if (!WriteFile(p->_handle, data, size, &done, NULL)) { return ESP_LOADER_ERROR_FAIL; }
    return done == size ? ESP_LOADER_SUCCESS : ESP_LOADER_ERROR_TIMEOUT;
}
static esp_loader_error_t port_read(esp_loader_port_t *port, uint8_t *data, uint16_t size, uint32_t timeout)
{
    win_port_t *p = self(port);
    const uint64_t end = GetTickCount64() + timeout;
    for (uint16_t got = 0; got < size;) {
        const uint64_t t = GetTickCount64();
        if (t >= end) { return ESP_LOADER_ERROR_TIMEOUT; }
        // Returns as soon as any byte is there.
        COMMTIMEOUTS limits = {MAXDWORD, MAXDWORD, (DWORD)(end - t), 0, 1000};
        SetCommTimeouts(p->_handle, &limits);
        DWORD done = 0;
        if (!ReadFile(p->_handle, data + got, (DWORD)(size - got), &done, NULL)) { return ESP_LOADER_ERROR_FAIL; }
        got = (uint16_t)(got + done);
    }
    return ESP_LOADER_SUCCESS;
}
static esp_loader_error_t change_rate(esp_loader_port_t *port, uint32_t rate)
{
    win_port_t *p = self(port);
    FlushFileBuffers(p->_handle);
    return set_rate(p, rate);
}
static void lines(win_port_t *p, bool boot_low, bool reset_low)
{
    EscapeCommFunction(p->_handle, boot_low ? SETDTR : CLRDTR);
    EscapeCommFunction(p->_handle, reset_low ? SETRTS : CLRRTS);
}
static void enter_bootloader(esp_loader_port_t *port)
{
    win_port_t *p = self(port);
    if (!p->auto_reset) { return; }
    // The classic reset of esptool: EN low, then GPIO0 low while EN rises.
    lines(p, false, true); Sleep(100);
    lines(p, true, false); Sleep(50);
    lines(p, false, false);
    PurgeComm(p->_handle, PURGE_RXCLEAR);
}
static void reset_target(esp_loader_port_t *port)
{
    win_port_t *p = self(port);
    if (!p->auto_reset) { return; }
    lines(p, false, true); Sleep(100); lines(p, false, false);
}
static void log_text(esp_loader_port_t *port, esp_loader_log_level_t level, const char *fmt, va_list args)
{
    (void)port; printf("  [%d] ", (int)level); vprintf(fmt, args); puts("");
}
const esp_loader_port_ops_t win_uart_ops = {
    .init = port_init, .deinit = port_deinit, .enter_bootloader = enter_bootloader, .reset_target = reset_target,
    .start_timer = start_timer, .remaining_time = remaining, .delay_ms = delay, .log = log_text,
    .change_transmission_rate = change_rate, .write = port_write, .read = port_read,
};
