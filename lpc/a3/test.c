/* A register-level model, never linked with port I/O. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static uint8_t reg[65536], chip[131072], before[131072], after[131072], result[131072], latch[128];
static unsigned reads, programs, erases, faults, ticks, fail_delay;
static bool no_ack, busy, lost, trip, bad_read, stuck_ack, drop_reset, corrupt_future;
static unsigned now_ms(void) { return ticks++; }
static bool delay_ms(unsigned ms) {
    if (ms == fail_delay)
        return false;
    ticks += ms;
    return true;
}
static uint8_t get(unsigned i) {
    if (i == 0xff1e && !(reg[0xff1d] & 4))
        return 0x90;
    if (i == 0xfead && busy)
        return 10;
    return reg[i];
}
static void put(unsigned i, uint8_t v) {
    if (i == 0xfeac && (reg[0xfe9e] & 16) && v != 3) {
        assert((reg[0xff1d] & 7) == 4);
        assert(reg[0xff1e] == (v == 0x20 ? 0x30 : 0x0f));
    }
    if (i == 0xff14 && (v & 1) && drop_reset)
        return;
    if (i == 0xff1e && reg[0x55] && v == 0x30)
        return;
    if (i == 0xff1e)
        assert(reg[0xff1d] == 4);
    if (i == 0xff1d)
        assert((v == 4 || !v) && (reg[0xff14] & 1));
    if (i == 0xfc22)
        assert(0); /* never touch GPIO16 */
    reg[i] = v;
    if (i == 0xf982 && v == 3 && !no_ack) {
        assert(reg[0xf98b] == 0x59 && reg[0xf98c] == 0xf2);
        reg[i] = 1;
        reg[0xf554] = 0xa5;
        assert(reg[0xf6a7] == 0x18);
        memcpy(chip + 0x1dc80, chip + 0x1dc00, 128);
        memset(chip + 0x1dc00, 0, 128);
        reg[0xf6a7]++;
    }
    if (i == 0xff14 && !(v & 1) && !stuck_ack)
        reg[0xf554] = 0;
    if (i != 0xfeac)
        return;
    assert((reg[0xff14] & 1) && (reg[0xfead] & 8));
    unsigned a = reg[0xfea8] + 256u * reg[0xfea9] + 65536u * reg[0xfeaa];
    assert(a < sizeof(chip));
    if (v == 3) {
        reg[0xfeab] = chip[a];
        if (bad_read && reads == 131072 + 42)
            reg[0xfeab] ^= 1;
        reads++;
        return;
    }
    if (v != 0x80)
        assert(a >= 0x2000 && a < 0x1d000);
    switch (v) {
    case 0x20:
        assert(!(a % 128));
        erases++;
        memset(chip + a, 0, 128);
        break;
    case 0x80:
        memset(latch, 0, 128);
        break;
    case 2:
        latch[a % 128] = reg[0xfeab];
        break;
    case 0x70:
        programs++;
        memcpy(chip + (a & ~127u), latch, 128);
        if (faults) {
            faults--;
            chip[a] ^= 1;
            if (corrupt_future)
                chip[0x1cfff] ^= 1;
        }
        if (lost)
            reg[0xff14] = 0;
        if (trip)
            busy = true;
        break;
    default:
        assert(0);
    }
}
#include "engine.h"

static void init(void) {
    memset(reg, 0, sizeof(reg));
    reg[0xff00] = 0xc3;
    reg[0xff24] = 4;
    reg[0xf4a3] = 0x80;
    reg[0xf4ce] = 75;
    reg[0xf980] = 0x5a;
    reg[0xf981] = 0xa5;
    memcpy(reg + 0xfa97, "P10AAL.000", 10);
    for (unsigned i = 0; i < sizeof(chip); i++)
        chip[i] = (uint8_t)(i ^ (i >> 8) ^ (i >> 16));
    chip[0x4005] = 9;
    memcpy(before, chip, sizeof(chip));
    memcpy(after, chip, sizeof(chip));

    reads = programs = erases = faults = ticks = fail_delay = 0;
    no_ack = busy = lost = trip = bad_read = stuck_ack = drop_reset = false;
    corrupt_future = false;
}

/* Simulate the session without publishing a laptop's original or readback. */
static void setup(void) {
    init();
    reg[0xff00] = 0xa3;
    reg[0xff1f] = 0x12;
    reg[0xff1e] = 0x1f;
    reg[0xff17] = 0x83;
    reg[0xfe9e] = 0x10;
    reg[0xed7b] = 1;
    reg[0xfc12] = 0x29;
    reg[0xfc22] = 0x20;
    reg[0xf4ce] = 7;
    reg[0xf6a7] = 0x18;
    memset(chip + END, 0, 0x1000);
    chip[END + 0x18 * PAGE] = 0x5a;
    chip[END + 0x18 * PAGE + 1] = 0xa5;
    memcpy(before, chip, SIZE);
    memcpy(before + END + 0x19 * PAGE, before + END + 0x18 * PAGE, PAGE);
    memset(before + END + 0x18 * PAGE, 0, PAGE);
    memcpy(after, before, SIZE);
    for (unsigned i = 0; i < 177; ++i)
        after[(i < 7 ? 0x4000 : 0x10000) + i * PAGE] ^= 0x55;
}
int main(void) {
    setup();
    memcpy(before, chip, SIZE);
    memcpy(after + END, chip + END, SIZE - END);
    assert(transaction(before, after, result) == BACKUP && !erases && !programs && !reg[RESET]);
    setup();
    assert(transaction(before, after, result) == OK);
    assert(erases == 177 && programs == 177 && reads >= 4 * SIZE && !memcmp(chip, after, SIZE));
    assert(!reg[RESET] && !reg[CFG] && !reg[ACK] && reg[0xff1d] == 0 && reg[0xff1e] == 0x1f &&
           reg[0xfc22] == 0x20);
    puts("PASS 177 pages, two full reads before and after, bank and GPIO restored");
    setup();
    chip[0x1db00] ^= 1;
    assert(transaction(before, after, result) == BACKUP && !erases && !reg[RESET]);
    setup();
    reg[0x55] = 1;
    assert(transaction(before, after, result) == STATE && !erases && !reg[RESET] &&
           reg[0xff1e] == 0x1f && reg[0xff1d] == 0);
    setup();
    reg[0xff1e] = 0x90;
    assert(transaction(before, after, result) == STATE && !erases && !reg[RESET] && !reg[0xff1d]);
    setup();
    reg[0xff1f] = 0;
    assert(transaction(before, after, result) != 0 && !erases && !reg[RESET]);
    setup();
    reg[0xf4a3] = 0;
    assert(transaction(before, after, result) == POWER && !erases && !reg[RESET]);
    setup();
    reg[0xfc12] |= 0x40;
    assert(transaction(before, after, result) != 0 && !erases && !reg[RESET]);
    setup();
    reg[0xf6a7]++;
    assert(transaction(before, after, result) != 0 && !erases && !reg[RESET]);
    setup();
    after[0x1d000] ^= 1;
    assert(transaction(before, after, result) == RANGE && !erases);
    setup();
    bad_read = true;
    assert(transaction(before, after, result) == UNSTABLE && !erases && !reg[RESET]);
    setup();
    faults = 1;
    assert(transaction(before, after, result) == RESTORED && !memcmp(chip, before, SIZE));
    setup();
    faults = 2;
    assert(transaction(before, after, result) == RECOVERY && reg[RESET]);
    setup();
    trip = true;
    assert(transaction(before, after, result) == RECOVERY && reg[RESET]);
    setup();
    lost = true;
    assert(transaction(before, after, result) == RECOVERY);
    setup();
    no_ack = true;
    assert(transaction(before, after, result) == HANDSHAKE && !erases);
    puts("PASS stale slot, unstable data, wrong divider, identity, power, GPIO, preserved ranges, "
         "rollback and faults");
}
