/* rtlfw.c -- Realtek's Bluetooth firmware file, first format:
 *
 *   0   "Realtech"          8   version (4 bytes)      12  number of parts n (2)
 *   14  n x 2: for which chip version (ROM version + 1)
 *   ..  n x 2: length       ..  n x 4: place in the file
 *   at the very end 51 04 fd 77
 *
 * The part goes to the chip with its last 4 bytes replaced by the version.  All numbers low byte first. */
#include <string.h>
#include "bt.h"

static unsigned u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

int rtlfw_find(const uint8_t *fw, unsigned len, unsigned rom, const uint8_t **patch, unsigned *patchlen, uint8_t version[4])
{
    unsigned n, i;

    if (len < 14 + 8 + 4 || memcmp(fw, "Realtech", 8) || memcmp(fw + len - 4, "\x51\x04\xfd\x77", 4)) return -1;
    n = u16(fw + 12);
    if (n > (len - 14) / 8) return -1;
    for (i = 0; i < n; i++) {
        uint32_t at = u32(fw + 14 + 4 * n + 4 * i), l = u16(fw + 14 + 2 * n + 2 * i);
        if (u16(fw + 14 + 2 * i) != rom + 1) continue;
        if (l < 4 || at > len || l > len - at) return -1;
        *patch = fw + at; *patchlen = l; memcpy(version, fw + 8, 4);
        return 0;
    }
    return -1;
}
