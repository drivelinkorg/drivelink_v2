// DU1 trial: a Windows port for esp-serial-flasher.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_loader_io.h"
typedef struct {
    esp_loader_port_t port;
    const char *device;     // COM3
    uint32_t baudrate;
    bool auto_reset;        // drive EN and GPIO0 through RTS and DTR
    void *_handle;
    uint64_t _deadline;
} win_port_t;
extern const esp_loader_port_ops_t win_uart_ops;
