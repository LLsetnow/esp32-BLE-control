#include "mesh_internal.h"
// ESP-IDF v6.1.1 internal headers for zero-IDF-patch status snooping & Provisioner node registration
#include "mesh/adapter.h"
#include "net.h"
#include "crypto.h"
#include "access.h"
#include "pvnr_mgmt.h"

static const char *TAG = "AMARAN_MESH";

/* ---- Zero-IDF-Patch Bidirectional Status Snoop via --wrap --------------- */
#define SNOOP_DEDUP_SIZE 32
static struct {
    uint16_t src;
    uint32_t seq;
} s_dedup[SNOOP_DEDUP_SIZE];
static int s_dedup_next = 0;

static bool snoop_seen_before(uint16_t src, uint32_t seq) {
    for (int i = 0; i < SNOOP_DEDUP_SIZE; i++) {
        if (s_dedup[i].src == src && s_dedup[i].seq == seq) return true;
    }
    s_dedup[s_dedup_next].src = src;
    s_dedup[s_dedup_next].seq = seq;
    s_dedup_next = (s_dedup_next + 1) % SNOOP_DEDUP_SIZE;
    return false;
}

static void snoop_net_pdu(const uint8_t *raw, size_t raw_len, int8_t rssi) {
    if (!mesh_runtime.provisioned || !mesh_runtime.status_cb || !raw) return;
    if (raw_len < BLE_MESH_NET_HDR_LEN + 5 || raw_len > 29) return;

    struct bt_mesh_subnet *sub = bt_mesh.p_sub[0];
    if (!sub || sub->net_idx == BLE_MESH_KEY_UNUSED) return;

    struct bt_mesh_app_key *akey = bt_mesh.p_app_keys[0];
    if (!akey || akey->net_idx == BLE_MESH_KEY_UNUSED) return;

    uint8_t nid = raw[0] & 0x7F;
    if (nid != sub->keys[0].nid) return;

    uint8_t ivi = (raw[0] >> 7) & 0x01;
    uint32_t iv_index = bt_mesh.iv_index;
    if (ivi != (iv_index & 0x01)) {
        if (iv_index == 0) return;
        iv_index--;
    }

    uint8_t copy[29];
    memcpy(copy, raw, raw_len);

    if (bt_mesh_net_obfuscate(copy, iv_index, sub->keys[0].privacy) != 0) return;
    if ((copy[1] & 0x80) != 0) return; // CTL=1 is control PDU

    struct net_buf_simple buf = {
        .data   = copy,
        .len    = (uint16_t)raw_len,
        .size   = sizeof(copy),
        .__buf  = copy,
    };

    if (bt_mesh_net_decrypt(sub->keys[0].enc, &buf, iv_index, false, false) != 0) return;
    if (buf.len < BLE_MESH_NET_HDR_LEN + 1 + 4) return;

    uint32_t seq = ((uint32_t)copy[2] << 16) | ((uint32_t)copy[3] << 8) | copy[4];
    uint16_t src = ((uint16_t)copy[5] << 8) | copy[6];
    uint16_t dst = ((uint16_t)copy[7] << 8) | copy[8];

    if (src == mesh_config.cfg.node_addr || !ESP_BLE_MESH_ADDR_IS_UNICAST(src) || mesh_nanlite_mesh_slot(src) >= 0) return;

    const uint8_t *lt_pdu = &copy[BLE_MESH_NET_HDR_LEN];
    size_t lt_len = buf.len - BLE_MESH_NET_HDR_LEN;
    if ((lt_pdu[0] & 0x80) != 0) {
        ESP_LOGD(TAG, "[SNOOP] seg pkt src=0x%04X dst=0x%04X lt0=0x%02X len=%u",
                 src, dst, lt_pdu[0], (unsigned)lt_len);
        return; // Segmented
    }
    if ((lt_pdu[0] & 0x40) == 0) return; // AKF=0 (DevKey)

    uint8_t aid = lt_pdu[0] & 0x3F;
    if (aid != akey->keys[0].id) {
        ESP_LOGW(TAG, "[SNOOP] aid mismatch src=0x%04X got=0x%02X want=0x%02X",
                 src, aid, akey->keys[0].id);
        return;
    }

    size_t enc_app_len = lt_len - 1;
    if (enc_app_len <= 4 || enc_app_len > 15) return;

    // bt_mesh_app_decrypt expects buf->len to be the payload length EXCLUDING the 4-byte TransMIC
    // (the 4-byte TransMIC sits immediately after buf->data[buf->len]).
    uint8_t out_mem[20];
    struct net_buf_simple enc_buf = {
        .data  = (uint8_t *)(lt_pdu + 1),
        .len   = (uint16_t)(enc_app_len - 4),
        .size  = (uint16_t)enc_app_len,
        .__buf = (uint8_t *)(lt_pdu + 1),
    };
    struct net_buf_simple dec_buf = {
        .data  = out_mem,
        .len   = 0,
        .size  = sizeof(out_mem),
        .__buf = out_mem,
    };

    if (bt_mesh_app_decrypt(akey->keys[0].val, false, 0, &enc_buf, &dec_buf,
                            NULL, src, dst, seq, iv_index) != 0) {
        ESP_LOGW(TAG, "[SNOOP] app_decrypt failed src=0x%04X dst=0x%04X seq=%lu aid=0x%02X len=%u",
                 src, dst, (unsigned long)seq, aid, (unsigned)enc_app_len);
        return;
    }

    if (snoop_seen_before(src, seq)) return;

    if (dec_buf.len >= 1) {
        ESP_LOGI(TAG, "[SNOOP DEC] src=0x%04X dst=0x%04X rssi=%d len=%u op=0x%02X b1=0x%02X b2=0x%02X",
                 src, dst, rssi, (unsigned)dec_buf.len, dec_buf.data[0],
                 dec_buf.len > 1 ? dec_buf.data[1] : 0,
                 dec_buf.len > 2 ? dec_buf.data[2] : 0);
    }

    const godox_model_t *gd = mesh_godox_node(src);
    if (dst == mesh_config.cfg.node_addr && dec_buf.len == 3 + GODOX_FRAME_SIZE &&
        dec_buf.data[0] == GODOX_RESPONSE && dec_buf.data[1] == (GODOX_COMPANY_ID & 0xff) &&
        dec_buf.data[2] == (GODOX_COMPANY_ID >> 8)) {
        const uint8_t *frame = dec_buf.data + 3;
        amaran_status_t report;
        if (!gd) {
            // Removed slots are outside the normal RX path. Only accept the
            // requested CCT report, validated against the retired model.
            mesh_lock_state();
            if (mesh_restore_running && mesh_pair.state == AMARAN_PAIR_RESTORING &&
                mesh_pair.assigned_addr == src && frame[0] == 0xa0 &&
                godox_decode(&mesh_pair.godox->profile, frame, GODOX_FRAME_SIZE, &report))
                mesh_pair.restore_reply = true;
            mesh_unlock_state();
            return;
        }
        ESP_LOGI(TAG, "[GODOX RX] src=0x%04X %02x %02x %02x %02x %02x %02x %02x %02x", src,
                 frame[0], frame[1], frame[2], frame[3], frame[4], frame[5], frame[6], frame[7]);
        int slot = mesh_godox_slot(src);
        if (slot < 0 || !godox_status_valid(frame, GODOX_FRAME_SIZE)) return;
        // A0 and A1 are independent caches. A stale mode is evidence of
        // presence only and must never flip an HSI control back to CCT.
        if (!godox_decode(&gd->profile, frame, GODOX_FRAME_SIZE, &report) ||
            report.is_hs != mesh_runtime.godox_hsi[slot])
            report = (amaran_status_t){.valid = true, .presence_only = true};
        mesh_runtime.rx_snoop_count++;
        mesh_runtime.status_cb(src, rssi, &report);
        return;
    }
    if (gd || dec_buf.len < 11 || dec_buf.data[0] != AMARAN_TELINK_OPCODE) return;

    amaran_version_t ver;
    if (amaran_telink_decode_version(&dec_buf.data[1], &ver)) {
        ESP_LOGI(TAG, "[TELINK VER] src=0x%04X fn=%u led=%u %uK-%uK pv=%u",
                 src, ver.function, ver.led_type, ver.min_k, ver.max_k, ver.protocol_version);
        mesh_lock_state();
        for (int i = 0; i < NAME_CACHE_MAX; ++i) {
            if (mesh_discovery.name_cache[i].used && mesh_discovery.name_cache[i].sidus_report &&
                mesh_discovery.name_cache[i].reported_addr == src) {
                mesh_discovery.name_cache[i].live_ver = ver;
            }
        }
        for (int i = 0; i < AMARAN_SLOT_COUNT; ++i) {
            if (mesh_config.cfg.slot_paired[i] && mesh_config.cfg.slot_addr[i] == src && !godox_saved(mesh_config.cfg.slot_kind[i])) {
                bool changed = !mesh_config.slot_ver[i].valid ||
                               mesh_config.slot_ver[i].kind != ver.kind ||
                               mesh_config.slot_ver[i].min_k != ver.min_k ||
                               mesh_config.slot_ver[i].max_k != ver.max_k;
                mesh_config.slot_ver[i] = ver;
                if (changed) mesh_runtime.caps_pending = true;
            }
        }
        if (mesh_restore_running && mesh_pair.state == AMARAN_PAIR_RESTORING &&
            !mesh_pair.godox && mesh_pair.assigned_addr == src) {
            mesh_pair.restore_reply = true;
            mesh_pair.restore_ver = ver;
        }
        mesh_unlock_state();
        return;
    }

    amaran_status_t st;
    if (amaran_telink_decode_status(&dec_buf.data[1], &st)) {
        mesh_lock_state();
        if (mesh_restore_running && mesh_pair.state == AMARAN_PAIR_RESTORING &&
            !mesh_pair.godox && mesh_pair.assigned_addr == src) {
            mesh_pair.restore_reply = true;
        }
        mesh_unlock_state();
        mesh_runtime.rx_snoop_count++;
        ESP_LOGI(TAG, "[SNOOP RX] src=0x%04X rssi=%d on=%d %s bri=%u%% cct=%uK gm=%d h=%u s=%u",
                 src, rssi, st.on ? 1 : 0, st.is_hs ? "HSI" : "CCT",
                 st.intensity / 10, st.cct_kelvin, st.gm, st.hue, st.sat);
        mesh_runtime.status_cb(src, rssi, &st);
    }
}

extern void __real_bt_mesh_generic_net_recv(struct net_buf_simple *data,
                                            struct bt_mesh_net_rx *rx,
                                            enum bt_mesh_net_if net_if);

void __wrap_bt_mesh_generic_net_recv(struct net_buf_simple *data,
                                     struct bt_mesh_net_rx *rx,
                                     enum bt_mesh_net_if net_if) {
    if (data && data->len >= BLE_MESH_NET_HDR_LEN + 5) {
        int8_t rssi = rx ? rx->ctx.recv_rssi : 0;
        snoop_net_pdu(data->data, data->len, rssi);
    }
    __real_bt_mesh_generic_net_recv(data, rx, net_if);
}

static void receive_nanlite(const esp_ble_mesh_msg_ctx_t *ctx, const uint8_t *msg, size_t len) {
    if (!ctx || !msg || !mesh_runtime.status_cb || ctx->app_idx != NANLITE_APP_KEY_INDEX ||
        ctx->net_idx != NET_KEY_INDEX || ctx->recv_dst != mesh_config.cfg.node_addr) return;
    int slot = mesh_nanlite_mesh_slot(ctx->addr);
    if (slot < 0) return;
    const amaran_profile_t *p = &nanlite_model_by_id(amaran_mesh_nanlite_model(slot))->profile;
    amaran_status_t report = {0};
    if (nanlite_mesh_decode_state(p, msg, len, &report)) {
        mesh_runtime.nl_full_state[slot] = true;
    } else if (mesh_runtime.nl_full_state[slot] || len != NANLITE_MESH_FRAME_SIZE ||
               !nanlite_mesh_decode_reply(p, msg, &report, NULL)) {
        return;
    }
    ++mesh_runtime.rx_snoop_count;
    mesh_runtime.status_cb(ctx->addr, ctx->recv_rssi, &report);
}

void mesh_custom_model_cb(esp_ble_mesh_model_cb_event_t event,
                            esp_ble_mesh_model_cb_param_t *param) {
    if (event == ESP_BLE_MESH_CLIENT_MODEL_RECV_PUBLISH_MSG_EVT &&
        param->client_recv_publish_msg.opcode == NANLITE_OP) {
        receive_nanlite(param->client_recv_publish_msg.ctx, param->client_recv_publish_msg.msg,
                        param->client_recv_publish_msg.length);
    } else if (event == ESP_BLE_MESH_MODEL_OPERATION_EVT && param->model_operation.ctx) {
        if (param->model_operation.opcode == NANLITE_OP)
            receive_nanlite(param->model_operation.ctx, param->model_operation.msg, param->model_operation.length);
        ESP_LOGI(TAG, "[MODEL RX] src=0x%04X dst=0x%04X op=0x%06lX len=%u rssi=%d",
                 param->model_operation.ctx->addr,
                 param->model_operation.ctx->recv_dst,
                 (unsigned long)param->model_operation.opcode,
                 param->model_operation.length,
                 param->model_operation.ctx->recv_rssi);
    } else if (event == ESP_BLE_MESH_MODEL_SEND_COMP_EVT && param->model_send_comp.err_code != 0) {
        mesh_runtime.tx_err_count++;
        ESP_LOGW(TAG, "Mesh TX err=%d op=0x%06lX",
                 param->model_send_comp.err_code,
                 (unsigned long)param->model_send_comp.opcode);
    }
}
