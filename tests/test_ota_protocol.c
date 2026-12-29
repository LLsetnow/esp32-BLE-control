#include "ota_protocol.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
    ota_stream_t s = {0};
    uint8_t begin[] = {OTA_BEGIN, 0x20, 1, 0, 0};
    uint8_t block[293] = {OTA_DATA};
    uint8_t end[] = {OTA_END};
    assert(!ota_stream_accept(&s, block, sizeof(block), 512));
    assert(!ota_stream_accept(&s, begin, 5, 287));
    assert(!ota_stream_accept(&s, begin, 4, 512));
    assert(ota_stream_accept(&s, begin, 5, 512));
    assert(!ota_stream_accept(&s, begin, 5, 512));
    assert(!ota_stream_accept(&s, end, 1, 512));
    assert(!ota_stream_accept(&s, block, 6, 512));
    block[5] = 0xe9;
    assert(ota_stream_accept(&s, block, 6, 512));
    assert(!ota_stream_accept(&s, block, 6, 512));
    block[1] = 2;
    assert(!ota_stream_accept(&s, block, 6, 512));
    block[1] = 1;
    assert(!ota_stream_accept(&s, block, sizeof(block), 512));
    assert(ota_stream_accept(&s, block, sizeof(block)-1, 512));
    assert(ota_stream_accept(&s, end, 1, 512));
    assert(s.complete && s.written == 288);
    assert(!ota_stream_accept(&s, end, 1, 512));
    puts("BLE OTA framing and ordering passed");
}
