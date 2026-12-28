#pragma once

#include "amaran_profile.h"
#include "amaran_telink.h"

#define GODOX_FRAME_SIZE 8
#define GODOX_COMPANY_ID 0x0211
#define GODOX_REQUEST 0xf0
#define GODOX_RESPONSE 0xf1
#define GODOX_ML100BI 0x66

typedef struct {
    uint8_t radio;
    amaran_profile_t profile;
} godox_model_t;

// Separate from the pairing/scene blobs. Zero denotes no recorded intent.
typedef struct {
    uint16_t addr;
    uint8_t mac[6];
    uint8_t kind;
    uint8_t state;
} godox_power_record_t;

bool godox_power_matches(const godox_power_record_t *record, const uint8_t mac[6],
                         uint16_t addr, uint8_t kind);

extern const godox_model_t godox_models[];
extern const size_t godox_count;
const godox_model_t *godox_lookup(uint16_t radio);
const godox_model_t *godox_saved(uint8_t slot_kind);
uint8_t godox_slot_kind(const godox_model_t *model);
uint16_t godox_report_id(const uint8_t addr[6], const uint8_t *data, size_t len);
uint16_t godox_report_node(const uint8_t addr[6], const uint8_t *data, size_t len);
bool godox_proxy_service(uint8_t type, const uint8_t *data, size_t len);
bool godox_proxy_fresh(uint32_t now, uint32_t proxy_seen, uint32_t report_seen);
int godox_gm_limit(const amaran_profile_t *profile);
void godox_power(bool on, uint8_t frame[GODOX_FRAME_SIZE]);
void godox_cct(const amaran_profile_t *profile, uint8_t percent, uint16_t kelvin,
               int gm, uint8_t frame[GODOX_FRAME_SIZE]);
void godox_hsi(uint8_t percent, uint16_t hue, uint8_t sat, uint8_t frame[GODOX_FRAME_SIZE]);
void godox_query(bool hsi, uint8_t frame[GODOX_FRAME_SIZE]);
bool godox_status_valid(const uint8_t *frame, size_t len);
bool godox_decode(const amaran_profile_t *profile, const uint8_t *frame, size_t len,
                  amaran_status_t *out);
