#include "fixture_model.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    fixture_t fixtures[FIXTURE_COUNT] = {0};
    const int64_t now = 50000;
    fixture_list_t empty = fixture_list_at(fixtures, now);
    assert(empty.count == 0 && empty.online_mask == 0);

    // Slot 0 is online with power off. Slot 1 still has a stale 'on' bit.
    for (int i = 0; i < FIXTURE_COUNT; ++i) {
        fixtures[i] = (fixture_t){.id = i, .proto = PROTO_AMARAN_MESH,
                                  .paired = i != 4, .connected = true, .on = i != 0,
                                  .last_seen_ms = now};
    }
    fixtures[1].last_seen_ms = now - MESH_OFFLINE_MS;
    fixtures[2].last_seen_ms = now - MESH_OFFLINE_MS + 1;
    fixtures[3].last_seen_ms = 0;
    fixture_list_t first = fixture_list_at(fixtures, now);
    assert(first.count == 4 && first.online_count == 2 && first.online_mask == 5);
    assert(!memcmp(first.slots, (uint8_t[]){0, 2, 1, 3}, 4));

    // One light recovers as another expires. The count alone misses this change.
    fixtures[1].last_seen_ms = now + 1;
    fixture_list_t next = fixture_list_at(fixtures, now + 1);
    assert(next.online_count == first.online_count && next.online_mask == 3);
    assert(!memcmp(next.slots, (uint8_t[]){0, 1, 2, 3}, 4));

    fixtures[4].paired = true;
    fixtures[4].proto = PROTO_BLE_GATT;
    fixtures[4].last_seen_ms = 0;
    fixtures[0].connected = false;
    fixture_list_t full = fixture_list_at(fixtures, now + 2);
    assert(full.count == FIXTURE_COUNT && full.online_count == 2);
    assert(!memcmp(full.slots, (uint8_t[]){1, 4, 0, 2, 3}, FIXTURE_COUNT));
    for (int i = 0; i < FIXTURE_COUNT; ++i) assert(fixtures[i].id == i);
    puts("Fixture freshness and stable ordering passed");
}
