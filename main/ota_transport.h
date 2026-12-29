#pragma once
#include "ota_protocol.h"
#include "esp_err.h"

typedef struct {
    uint16_t conn, len;
    uint32_t transaction;
    uint8_t data[OTA_FRAME_BYTES];
} ota_request_t;

esp_err_t ota_transport_start(void);
bool ota_transport_receive(ota_request_t *request);
bool ota_transport_failed(void);
esp_err_t ota_transport_ack(const ota_request_t *request, bool accepted);
const char *ota_transport_name(void);
