#include "fixture_identity.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static const uint8_t uuid[16] = {1};
static const uint8_t read_response[] = {
    0xfa,0x55,0,0x11,1,6,2,1,1,0,0x32,0,0,1,0x9e,0x0d,0x0a
};

static const amaran_profile_t *tube(void) {
    return &nanlite_model_by_id(NANLITE_PAVOTUBE_II_6C)->profile;
}

static fixture_identity_t identify(const char *name, bool uart, bool feasy) {
    return fixture_identify_ble(name, 0, NULL, AMARAN_UNKNOWN, uart, feasy, NULL);
}

static void catalogue(void) {
    assert(nanlite_model_count == NANLITE_MODEL_COUNT);
    for (size_t i = 1; i < nanlite_model_count; ++i) {
        const nanlite_model_t *m = nanlite_model_by_id(i);
        assert(m->id == i && m->profile.min_k <= m->profile.max_k);
        assert(nanlite_identify(m->profile.name) == m);
        assert(identify(m->profile.name, false, false).brand == BRAND_NANLITE);
        assert(identify(m->profile.name, false, false).nanlite_transport == NANLITE_TRANSPORT_NONE);
        assert(identify(m->profile.name, true, false).nanlite_transport == NANLITE_TRANSPORT_UART);
        assert(identify(m->profile.name, false, true).nanlite_transport == NANLITE_TRANSPORT_MESH);
    }
    assert(!nanlite_model_by_id(255)->id);
    assert(nanlite_identify("NANLUX Evoke1200B")->id == NANLITE_EVOKE_1200B);
    assert(nanlite_identify("Nanlite PavoSlim 60CL")->id == NANLITE_PAVOSLIM_60CL);
    assert(nanlite_identify("pavotube2 15c")->id == NANLITE_PAVOTUBE_II_15C);
    assert(nanlite_identify("PTII30C")->id == NANLITE_PAVOTUBE_II_30C);
    assert(!nanlite_identify("Evoke 12000"));
}

static void legacy(void) {
    assert(!nanlite_identify("Nanlite PavoTube 15C"));
    assert(!nanlite_identify("PavoTube30C"));
    assert(identify("PavoTube 15C", true, false).brand == BRAND_UNKNOWN);
    assert(identify("PavoTube 30C", false, true).brand == BRAND_UNKNOWN);
    assert(!nanlite_legacy_tube("PavoTube II 30C"));
}

static void discovery(void) {
    uint8_t list[32] = {0};
    memcpy(list + 16, nanlite_uart_svc_uuid128, 16);
    assert(nanlite_ad_has_uart_service(7, list, sizeof(list)));
    assert(nanlite_ad_has_uart_service(6, list + 16, 16));
    assert(nanlite_ad_has_uart_service(0x21, list + 16, 16));
    assert(!nanlite_ad_has_uart_service(7, list, 31));
    assert(!nanlite_ad_has_uart_service(7, nanlite_uart_tx_uuid128, 16));
    assert(nanlite_ad_has_feasy_service(3, (uint8_t[]){0x27,0x18,0xf0,0xff}, 4));
    assert(!nanlite_ad_has_feasy_service(3, (uint8_t[]){0xf0,0xff,1}, 3));
    assert(!nanlite_ad_has_feasy_service(0x16, (uint8_t[]){0x27,0x18}, 2));
}

static void transport(void) {
    fixture_identity_t uart = identify("..NL 004 00000A", false, false);
    assert(uart.can_confirm && fixture_can_pair(uart, FIXTURE_BEARER_BLE_UART, NULL));
    assert(!fixture_can_pair(uart, 1, uuid));
    fixture_identity_t mesh = identify("NanGuang", false, true);
    assert(fixture_can_pair(mesh, 2, uuid));
    assert(!fixture_can_pair(mesh, 2, (uint8_t[16]){0}));
    assert(!fixture_can_pair(mesh, FIXTURE_BEARER_BLE_UART, NULL));
    assert(!fixture_can_pair(identify("PavoTube II 6C", false, false), FIXTURE_BEARER_BLE_UART, NULL));
    assert(identify("Thermostat", false, true).brand == BRAND_UNKNOWN);
    assert(identify("Serial adapter", true, false).brand == BRAND_UNKNOWN);
    assert(identify("GD_LED", false, true).brand == BRAND_GODOX);
    assert(identify("SLCK Light", true, false).brand == BRAND_SIDUS);
    assert(identify("Godox Nanlite", false, true).brand == BRAND_CONFLICT);
    assert(identify("amaran Nanlux", true, false).brand == BRAND_CONFLICT);
}

static void persistence(void) {
    uint8_t mac[6] = {1,2,3,4,5,6}, other[6] = {2,2,3,4,5,6};
    nanlite_slot_meta_t meta = {.transport=NANLITE_TRANSPORT_UART, .addr_type=1, .model_id=8};
    memcpy(meta.mac, mac, 6);
    assert(nanlite_bound_transport(&meta, mac, 0) == NANLITE_TRANSPORT_UART);
    assert(!nanlite_bound_transport(&meta, other, 0));
    assert(!nanlite_bound_transport(&meta, mac, 2));
    meta.addr_type = 4;
    assert(!nanlite_bound_transport(&meta, mac, 0));
    meta.transport = NANLITE_TRANSPORT_MESH;
    meta.mesh_addr = 4;
    assert(nanlite_bound_transport(&meta, mac, 4) == NANLITE_TRANSPORT_MESH);
    assert(!nanlite_bound_transport(&meta, mac, 6));
    meta.model_id = 255;
    assert(!nanlite_bound_transport(&meta, mac, 4));
    assert(nanlite_endpoint_conflicts(NANLITE_TRANSPORT_MESH, mac, 4, other, 4));
    assert(nanlite_endpoint_conflicts(NANLITE_TRANSPORT_UART, mac, 0, mac, 8));
    assert(!nanlite_endpoint_conflicts(NANLITE_TRANSPORT_UART, mac, 0, other, 0));
}

static void uart_vectors(void) {
    // Published PavoTube II 6C write, query and notification captures (vmedea).
    uint8_t b[64];
    assert(nanlite_uart_brightness(3, 50, b, sizeof(b)) == 17);
    assert(!memcmp(b, (uint8_t[]){0xfa,0x55,0,17,1,3,32,1,1,0,50,0,4,1,0xbd,13,10}, 17));
    assert(nanlite_uart_read_param(6, 1, b, sizeof(b)) == 17);
    assert(!memcmp(b, (uint8_t[]){0xfa,0x55,0,17,1,6,1,1,1,0,0,0,0,1,0x6b,13,10}, 17));
    amaran_status_t st = {0};
    assert(nanlite_uart_decode_frame(read_response, 17, tube(), &st, NULL));
    assert(st.valid && st.on && st.intensity == 500 && st.command_type == 1);
}

static void uart_corruption(void) {
    amaran_status_t st = {0};
    uint8_t b[64];
    for (size_t i = 0; i < sizeof(read_response); ++i) {
        memcpy(b, read_response, sizeof(read_response));
        b[i] ^= 1;
        assert(!nanlite_uart_decode_frame(b, 17, tube(), &st, NULL));
        assert(!nanlite_uart_decode_frame(read_response, i, tube(), &st, NULL));
    }
    assert(!nanlite_uart_wrap(read_response, SIZE_MAX, b, sizeof(b)));
    assert(!nanlite_uart_brightness(2, 45, b, 16));
    assert(!nanlite_uart_write_param(1, 2, NULL, b, 64));
}

static void uart_stream(void) {
    uint8_t b[64];
    nanlite_uart_stream_t stream = {0};
    uint8_t junk[] = {0,0xfa,0xfa,0x55,0xff,0xff,0xfa};
    for (size_t i = 0; i < sizeof(junk); ++i) assert(!nanlite_uart_stream_push(&stream, junk[i], b));
    for (int n = 0; n < 2; ++n) {
        for (size_t i = 0; i < 17; ++i)
            assert(nanlite_uart_stream_push(&stream, read_response[i], b) == (i == 16 ? 17u : 0u));
        assert(!memcmp(b, read_response, 17));
    }
    nanlite_uart_stream_reset(&stream);
    assert(!stream.len);
}

static void uart_modes(void) {
    uint8_t b[64];
    assert(nanlite_uart_mode_cct(7, tube(), 110, 1500, -150, b, sizeof(b)) == 27);
    assert(!memcmp(b + 12, (uint8_t[]){11,0,100,2,2,1,0x0a,0x8c,0xff,0x9c,1}, 11));
    assert(nanlite_uart_mode_hsi(1, 42, 299, 88, b, sizeof(b)) == 24);
    assert(!memcmp(b + 12, (uint8_t[]){8,0,42,3,1,1,43,88}, 8));
    assert(nanlite_uart_mode_hsi(1, 42, 299, 88, b, 20) == 0);
    assert(nanlite_gm_limit(tube(), NANLITE_TRANSPORT_MESH) == 50);
    assert(nanlite_gm_limit(tube(), NANLITE_TRANSPORT_UART) == 100);
    assert(!nanlite_gm_limit(&nanlite_model_by_id(NANLITE_FC_120B)->profile, NANLITE_TRANSPORT_UART));
}

static void mesh_models(void) {
    uint8_t page[20] = {[12]=1,[13]=1,[16]=0x11,[17]=0x11,[18]=0x11,[19]=0x11};
    assert(nanlite_mesh_primary_model(page, sizeof(page)));
    for (size_t i = 0; i < sizeof(page); ++i) assert(!nanlite_mesh_primary_model(page, i));
    page[18] = 0;
    assert(!nanlite_mesh_primary_model(page, sizeof(page)));
    page[12] = 255;
    assert(!nanlite_mesh_primary_model(page, sizeof(page)));
}

static void mesh_commands(void) {
    uint8_t b[8];
    nanlite_mesh_brightness(9, 50, b);
    assert(!memcmp(b, (uint8_t[]){1,32,1,1,0,50,0,0}, 8));
    nanlite_mesh_format_set(b, true);
    assert(b[4] == 1 && b[5] == 244 && b[7] == 1);
    nanlite_mesh_sat(2, 90, b);
    assert(!b[4] && b[5] == 90);
    nanlite_mesh_format_set(b, true);
    assert(b[4] == 90 && !b[5]);
    nanlite_mesh_mode(2, true, b);
    assert(!memcmp(b, (uint8_t[]){2,32,9,3,0,0,0,0}, 8));
    nanlite_mesh_query_state(7, b);
    assert(!memcmp(b, (uint8_t[]){7,1,3,1,0,0,0,0}, 8));
    nanlite_mesh_cct(0, tube(), 9000, b);
    assert(b[4] * 256 + b[5] == 7500);
    nanlite_mesh_gm(0, tube(), -80, b);
    assert(!b[4] && !b[5]);
}

static void mesh_replies(void) {
    amaran_status_t st = {0};
    uint8_t b[8] = {0,2,1,4,0,49,0,0};
    assert(nanlite_mesh_decode_reply(tube(), b, &st, NULL) && st.gm == -1);
    b[5] = 101;
    assert(!nanlite_mesh_decode_reply(tube(), b, &st, NULL));
    nanlite_mesh_brightness(1, 50, b);
    assert(!nanlite_mesh_decode_reply(tube(), b, &st, NULL));
    b[1] = 2;
    assert(nanlite_mesh_decode_reply(tube(), b, &st, NULL) && st.intensity == 500);
}

static void mesh_state(void) {
    amaran_status_t st = {0};
    uint8_t b[24] = {0,2,0,1,1,1,4,3,1,0,0,0,0,7,1,244,3,1,1,43,88};
    assert(nanlite_mesh_decode_state(tube(), b, 21, &st));
    assert(st.intensity == 500 && st.is_hs && st.hue == 299 && st.sat == 88);
    assert(!nanlite_mesh_decode_state(tube(), b, 20, &st));
    b[20] = 101;
    assert(!nanlite_mesh_decode_state(tube(), b, 21, &st));
    b[13] = 10; b[16] = 2; b[19] = 0x15; b[20] = 0xe0;
    assert(nanlite_mesh_decode_state(tube(), b, 24, &st) && st.cct_kelvin == 5600 && !st.is_hs);
    b[14] = 4;
    assert(!nanlite_mesh_decode_state(tube(), b, 24, &st));
}

int main(void) {
    void (*cases[])(void) = {catalogue, legacy, discovery, transport, persistence,
        uart_vectors, uart_corruption, uart_stream, uart_modes,
        mesh_models, mesh_commands, mesh_replies, mesh_state};
    size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) cases[i]();
    printf("Nanlite: %zu cases, %zu candidate profiles passed\n", n, nanlite_model_count - 1);
}
