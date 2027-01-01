/* clock.h -- the instrument cluster's clock (EMULATOR ONLY): E0.00 515 ShowTimeDate, for whoever subscribes to it on the MOST network: the CIC
 * (fake-mtp) and the Combox (fake-mlb).  The time is the computer's: a register of the machine has it (QEMU patch 0050; cic/qemu.py: -rtc base=localtime),
 * so it is right after a snapshot too.  The message (PROVEN, 528 of them in the car's recordings, and HmiMain's decoder 0x8be4e50):
 * 00 00, 05, hour, minute, second, day, 0F, month, year16.  05 and 0F never differ, what they say is not known. */
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <sys/mman.h>
#define CLOCK_EVERY 15                                            /* s: the car's cluster sends it that often, and at every full minute */
static unsigned clock_message(unsigned char v[11])                /* the seconds since 1970; 0: this machine has no clock */
{
    static volatile uint32_t *reg; struct tm d; time_t t; unsigned y;
    if (!reg) { void *m = mmap_device_memory(0, 0x1000, PROT_READ | PROT_NOCACHE, 0, 0x06BFF000); if (m == MAP_FAILED) return 0; reg = (volatile uint32_t *)m; }
    if (!(t = reg[0x40 / 4])) return 0;
    gmtime_r(&t, &d); y = d.tm_year + 1900; memset(v, 0, 11);
    v[2] = 5; v[3] = d.tm_hour; v[4] = d.tm_min; v[5] = d.tm_sec; v[6] = d.tm_mday; v[7] = 15; v[8] = d.tm_mon + 1; v[9] = y >> 8; v[10] = y;
    return t;
}
