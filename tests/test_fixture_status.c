#include "fixture_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    assert(FIXTURE_COUNT == 10);

    fixture_t fixtures[FIXTURE_COUNT] = {0};
    const int64_t now = 50000;
    fixture_list_t empty = fixture_list_at(fixtures, now);
    assert(empty.count == 0 && empty.online_mask == 0);

    // Pair first 5 slots (except slot 4). Slot 0 is online with power off; slot 1 is stale.
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        fixtures[i] = (fixture_t){.id = i, .proto = PROTO_AMARAN_MESH,
                                  .paired = (i < 4), .connected = true, .on = i != 0,
                                  .last_seen_ms = now};
    }
    fixtures[1].last_seen_ms = now - MESH_OFFLINE_MS;
    fixtures[2].last_seen_ms = now - MESH_OFFLINE_MS + 1;
    fixtures[3].last_seen_ms = 0;
    fixture_list_t first = fixture_list_at(fixtures, now);
    assert(first.count == 4 && first.online_count == 2 && first.online_mask == ((1u << 0) | (1u << 2)));
    assert(!memcmp(first.slots, (uint8_t[]){0, 2, 1, 3}, 4));

    // One light recovers as another expires. The count alone misses this change.
    fixtures[1].last_seen_ms = now + 1;
    fixture_list_t next = fixture_list_at(fixtures, now + 1);
    assert(next.online_count == first.online_count && next.online_mask == ((1u << 0) | (1u << 1)));
    assert(!memcmp(next.slots, (uint8_t[]){0, 1, 2, 3}, 4));

    // Fill all 10 slots with a mix of online Mesh, online GATT, and offline fixtures.
    fixtures[4].paired = true;
    fixtures[4].proto = PROTO_BLE_GATT;
    fixtures[4].last_seen_ms = 0;
    fixtures[0].connected = false;
    for (int i = 5; i < FIXTURE_COUNT; ++i) {
        fixtures[i].paired = true;
        fixtures[i].connected = true;
        fixtures[i].last_seen_ms = (i % 2 == 1) ? (now + 2) : (now + 2 - MESH_OFFLINE_MS);
    }
    fixture_list_t full = fixture_list_at(fixtures, now + 2);
    assert(full.count == FIXTURE_COUNT && full.online_count == 5);
    assert(full.online_mask == ((1u << 1) | (1u << 4) | (1u << 5) | (1u << 7) | (1u << 9)));
    assert(!memcmp(full.slots, (uint8_t[]){1, 4, 5, 7, 9, 0, 2, 3, 6, 8}, FIXTURE_COUNT));
    for (int i = 0; i < FIXTURE_COUNT; ++i) assert(fixtures[i].id == i);
    fixtures[1].proto = PROTO_NANLITE_UART;
    fixtures[2].proto = PROTO_NANLITE_MESH;
    assert(fixture_is_online_at(&fixtures[1], now + 2));
    assert(!fixture_is_online_at(&fixtures[1], now + 1 + MESH_OFFLINE_MS));
    assert(!fixture_is_online_at(&fixtures[2], now + 2));
    assert(fixture_uses_nanlite(&fixtures[1]) && !fixture_uses_mesh(&fixtures[1]));
    assert(fixture_uses_nanlite(&fixtures[2]) && fixture_uses_mesh(&fixtures[2]));
    puts("Fixture freshness and stable ordering passed");
}
