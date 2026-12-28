#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "amaran_profile.h"
#include "amaran_telink.h"

// ============================================================================
// Nanlite / Nanlux (南光) Dual-Protocol Definitions
//   1. BLE UART ("app protocol", USR-IOT WH-BLE 102):
//      Service 0003cdd0-0000-1000-8000-00805f9b0131
//      TX Notify 0003cdd1, RX Write 0003cdd2
//      Envelope: FA 55 <len_be> 01 <payload> <sum+1_be> 0D 0A
//   2. Feasycom BLE Mesh:
//      Vendor Company 0x1111, Model 0x1111, Opcode 0xC1
//      Fast Command (8B): [roll, func, 0x01, opt, val_hi, val_lo, ch_hi, ch_lo]
// ============================================================================

#define NANLITE_UART_FRAME_OVERHEAD   9
#define NANLITE_UART_SHORT_FRAME_LEN  17
#define NANLITE_UART_MAX_FRAME_LEN    64
#define NANLITE_UART_BLE_CHUNK_MAX    20

#define NANLITE_MESH_COMPANY_ID       0x1111
#define NANLITE_MESH_MODEL_ID         0x1111
#define NANLITE_MESH_OPCODE           0xC1
#define NANLITE_MESH_FRAME_SIZE       8
#define NANLITE_FEASY_SVC_UUID16      0xFFF0

// Shared application parameter IDs (Group 0x01 across RF, BLE UART, and BLE Mesh)
#define NANLITE_OPT_BRIGHTNESS        0x01
#define NANLITE_OPT_CCT               0x03
#define NANLITE_OPT_GM                0x04
#define NANLITE_OPT_HUE               0x05
#define NANLITE_OPT_SAT               0x0C

// UART packet flag bits
#define NANLITE_FLAG_READ_REQ         0x01
#define NANLITE_FLAG_READ_RESP        0x02
#define NANLITE_FLAG_EXTPKT           0x04
#define NANLITE_FLAG_WRITE_REQ        0x20

// 128-bit UUIDs in BLE little-endian byte order
extern const uint8_t nanlite_uart_svc_uuid128[16];
extern const uint8_t nanlite_uart_tx_uuid128[16];
extern const uint8_t nanlite_uart_rx_uuid128[16];


typedef enum {
    NANLITE_TRANSPORT_NONE = 0,
    NANLITE_TRANSPORT_UART = 1,  // Direct BLE GATT UART (0003cdd0)
    NANLITE_TRANSPORT_MESH = 2,  // Feasycom BLE Mesh (0x1111:0x1111)
} nanlite_transport_t;

typedef struct {
    uint8_t transport;   // nanlite_transport_t (0 = not Nanlite)
    uint8_t model_id;    // nanlite_model_id_t (0 = generic/auto)
    uint8_t addr_type;   // BLE address type for UART GATT connect
    uint8_t manual;
    uint8_t mac[6];
    uint16_t mesh_addr;
} nanlite_slot_meta_t;
nanlite_transport_t nanlite_bound_transport(const nanlite_slot_meta_t *meta,
                                             const uint8_t mac[6], uint16_t addr);
bool nanlite_endpoint_conflicts(nanlite_transport_t transport, const uint8_t mac[6], uint16_t addr,
                                const uint8_t paired_mac[6], uint16_t paired_addr);

// Stable IDs persisted in NVS (nanlite_v1). Zero means generic / auto.
// Append new models only; never renumber existing IDs.
typedef enum {
    NANLITE_MODEL_UNKNOWN = 0,
    // Nanlux Evoke series
    NANLITE_EVOKE_150C = 1,
    NANLITE_EVOKE_600C = 2,
    NANLITE_EVOKE_900C = 3,
    NANLITE_EVOKE_1200 = 4,
    NANLITE_EVOKE_1200B = 5,
    NANLITE_EVOKE_2400B = 6,
    NANLITE_EVOKE_5000B = 7,
    // PavoTube II C / X tube lights
    NANLITE_PAVOTUBE_II_6C = 8,
    NANLITE_PAVOTUBE_II_6CP = 9,
    NANLITE_PAVOTUBE_II_6XR = 10,
    NANLITE_PAVOTUBE_II_15C = 11,
    NANLITE_PAVOTUBE_II_30C = 12,
    NANLITE_PAVOTUBE_II_15X = 13,
    NANLITE_PAVOTUBE_II_30X = 14,
    NANLITE_PAVOTUBE_II_60X = 15,
    NANLITE_PAVOTUBE_T8_7X = 16,
    // FC spotlight series
    NANLITE_FC_60B = 17,
    NANLITE_FC_120B = 18,
    NANLITE_FC_120C = 19,
    NANLITE_FC_300B = 20,
    NANLITE_FC_500B = 21,
    NANLITE_FC_500C = 22,
    // vela all-in-one spotlight series
    NANLITE_VELA_150B = 23,
    NANLITE_VELA_150C = 24,
    NANLITE_VELA_300B = 25,
    NANLITE_VELA_300C = 26,
    // PavoSlim LED panel series
    NANLITE_PAVOSLIM_60B = 27,
    NANLITE_PAVOSLIM_60C = 28,
    NANLITE_PAVOSLIM_60CL = 29,
    NANLITE_PAVOSLIM_120B = 30,
    NANLITE_PAVOSLIM_120C = 31,
    NANLITE_PAVOSLIM_240B = 32,
    NANLITE_PAVOSLIM_240C = 33,
    NANLITE_PAVOSLIM_240CL = 34,
    // FS / Forza / MixPanel / LitoLite
    NANLITE_FS_150B = 35,
    NANLITE_FS_200B = 36,
    NANLITE_FS_300B = 37,
    NANLITE_FS_300C = 38,
    NANLITE_FORZA_60B_II = 39,
    NANLITE_FORZA_60C = 40,
    NANLITE_FORZA_300B_II = 41,
    NANLITE_FORZA_500B_II = 42,
    NANLITE_FORZA_720B = 43,
    NANLITE_MIXPANEL_60 = 44,
    NANLITE_MIXPANEL_150 = 45,
    NANLITE_LITOLITE_5C = 46,
    NANLITE_MODEL_COUNT
} nanlite_model_id_t;

typedef struct {
    nanlite_model_id_t id;
    amaran_profile_t profile;
} nanlite_model_t;

extern const nanlite_model_t nanlite_models[];
extern const size_t nanlite_model_count;

const nanlite_model_t *nanlite_model_by_id(uint8_t id);
const nanlite_model_t *nanlite_identify(const char *name);
bool nanlite_legacy_tube(const char *name);
bool nanlite_is_brand_name(const char *name);
bool nanlite_name_is_uart(const char *name);
bool nanlite_ad_has_uart_service(uint8_t ad_type, const uint8_t *data, size_t len);
bool nanlite_ad_has_feasy_service(uint8_t ad_type, const uint8_t *data, size_t len);
int nanlite_gm_limit(const amaran_profile_t *profile, nanlite_transport_t transport);

// ---- Protocol 1: BLE UART (0003cdd0) ---------------------------------------
uint16_t nanlite_uart_checksum(const uint8_t *buf, size_t len);
size_t nanlite_uart_wrap(const uint8_t *payload, size_t payload_len,
                         uint8_t *out, size_t out_cap);
size_t nanlite_uart_write_param(uint8_t seq, uint8_t param, const uint8_t data[4],
                                uint8_t *out, size_t out_cap);
size_t nanlite_uart_read_param(uint8_t seq, uint8_t param, uint8_t *out, size_t out_cap);

size_t nanlite_uart_brightness(uint8_t seq, uint8_t pct, uint8_t *out, size_t out_cap);
size_t nanlite_uart_cct(uint8_t seq, const amaran_profile_t *profile, uint16_t kelvin,
                        uint8_t *out, size_t out_cap);
size_t nanlite_uart_gm(uint8_t seq, const amaran_profile_t *profile, int gm,
                       uint8_t *out, size_t out_cap);
size_t nanlite_uart_hue(uint8_t seq, uint16_t hue_deg, uint8_t *out, size_t out_cap);
size_t nanlite_uart_sat(uint8_t seq, uint8_t sat_pct, uint8_t *out, size_t out_cap);

size_t nanlite_uart_mode_cct(uint8_t seq, const amaran_profile_t *profile,
                             uint8_t pct, uint16_t kelvin, int gm,
                             uint8_t *out, size_t out_cap);
size_t nanlite_uart_mode_hsi(uint8_t seq, uint8_t pct, uint16_t hue_deg, uint8_t sat_pct,
                             uint8_t *out, size_t out_cap);
bool nanlite_uart_decode_frame(const uint8_t *frame, size_t len,
                               const amaran_profile_t *profile,
                               amaran_status_t *st, uint8_t *out_param);

typedef struct {
    uint8_t buf[NANLITE_UART_MAX_FRAME_LEN];
    size_t len;
} nanlite_uart_stream_t;

void nanlite_uart_stream_reset(nanlite_uart_stream_t *s);
// Feeds one byte from GATT TX notifications. Returns frame length (>0) in out_frame when complete.
size_t nanlite_uart_stream_push(nanlite_uart_stream_t *s, uint8_t byte,
                                uint8_t out_frame[NANLITE_UART_MAX_FRAME_LEN]);

// ---- Protocol 2: Feasycom BLE Mesh (0x1111:0x1111, opcode 0xC1) ------------
void nanlite_mesh_set(uint8_t roll, uint8_t option, uint16_t value,
                      uint8_t out[NANLITE_MESH_FRAME_SIZE]);
void nanlite_mesh_query(uint8_t roll, uint8_t option,
                        uint8_t out[NANLITE_MESH_FRAME_SIZE]);
void nanlite_mesh_brightness(uint8_t roll, uint8_t pct, uint8_t out[NANLITE_MESH_FRAME_SIZE]);
void nanlite_mesh_cct(uint8_t roll, const amaran_profile_t *profile, uint16_t kelvin,
                      uint8_t out[NANLITE_MESH_FRAME_SIZE]);
void nanlite_mesh_gm(uint8_t roll, const amaran_profile_t *profile, int gm,
                     uint8_t out[NANLITE_MESH_FRAME_SIZE]);
void nanlite_mesh_hue(uint8_t roll, uint16_t hue_deg, uint8_t out[NANLITE_MESH_FRAME_SIZE]);
void nanlite_mesh_sat(uint8_t roll, uint8_t sat_pct, uint8_t out[NANLITE_MESH_FRAME_SIZE]);
bool nanlite_mesh_decode_reply(const amaran_profile_t *profile,
                               const uint8_t frame[NANLITE_MESH_FRAME_SIZE],
                               amaran_status_t *st, uint8_t *out_option);


// Full-state Mesh dialect (reported by nanparty). Never infer it from a name.
#define NANLITE_OPT_STATE 0xFE
void nanlite_mesh_query_state(uint8_t roll, uint8_t out[8]);
void nanlite_mesh_mode(uint8_t roll, bool hsi, uint8_t out[8]);
void nanlite_mesh_format_set(uint8_t frame[8], bool full_state);
bool nanlite_mesh_decode_state(const amaran_profile_t *profile, const uint8_t *data,
                               size_t len, amaran_status_t *st);
bool nanlite_mesh_primary_model(const uint8_t *data, size_t len);
