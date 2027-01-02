// esp-serial-flasher asks for its SPI and SDIO transports by name. DriveLink has neither.
#include "esp_loader_protocol.h"

const esp_loader_protocol_ops_t *esp_loader_get_spi_ops(void) { return NULL; }
const esp_loader_protocol_ops_t *esp_loader_get_sdio_ops(void) { return NULL; }
