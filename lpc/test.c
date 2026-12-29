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
    reg[i] = v;
    if (i == 0xf982 && v == 3 && !no_ack) {
        assert(reg[0xf98b] == 0x59 && reg[0xf98c] == 0xf2);
        reg[i] = 1;
        reg[0xf554] = 0xa5;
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
    after[0x2000] ^= 1;
    after[0x1cfff] ^= 2;
    reads = programs = erases = faults = ticks = fail_delay = 0;
    no_ack = busy = lost = trip = bad_read = stuck_ack = drop_reset = false;
    corrupt_future = false;
}
#ifdef DIAGNOSTIC_DUMP
static void diagnostic_init(void) {
    init();
    reg[0xff00] = 0xa3;
    reg[0xf4ce] = 7;
    reg[0xfe9e] = 0x10;
    memcpy(reg + 0xfa97, "P\x01\0AAL.000", 10);
}
int main(void) {
    diagnostic_init();
    assert(transaction(NULL, NULL, result) == OK);
    assert(reads == 2 * SIZE && !memcmp(chip, result, SIZE) && !erases && !programs);
    assert(!reg[RESET] && !reg[CFG] && !reg[ACK]);
    diagnostic_init();
    assert(transaction(before, after, result) == RANGE && !reg[0xf98b] && !reads);
    diagnostic_init();
    reg[0xf4a3] = 0;
    assert(transaction(NULL, NULL, result) == POWER && !reg[0xf98b]);
    diagnostic_init();
    reg[0xf4a3] = 255;
    assert(transaction(NULL, NULL, result) == POWER && !reg[0xf98b]);
    diagnostic_init();
    reg[0xff00] = 0xc3;
    assert(transaction(NULL, NULL, result) == IDENTITY && !reg[0xf98b]);
    diagnostic_init();
    reg[0xfa98] = 0;
    assert(transaction(NULL, NULL, result) == IDENTITY && !reg[0xf98b]);
    diagnostic_init();
    bad_read = true;
    assert(transaction(NULL, NULL, result) == UNSTABLE && !reg[RESET] && !reg[CFG]);
    diagnostic_init();
    stuck_ack = true;
    assert(transaction(NULL, NULL, result) == RESUME && !reg[RESET] && !reg[CFG]);
    diagnostic_init();
    no_ack = true;
    assert(transaction(NULL, NULL, result) == HANDSHAKE && !reads);
    puts("PASS: A3:04 P10AAL AC-only double read, no writes, faults, cleanup");
}
#else
int main(void) {
    init();
    assert(transaction(NULL, NULL, result) == 0);
    assert(reads == 2 * SIZE && !memcmp(chip, result, SIZE) && !erases && !programs);
    assert(!reg[0xff14] && !reg[0xfead] && !reg[0xf554]);
    init();
    reg[0xff00] = 0;
    assert(transaction(NULL, NULL, result) != 0 && !reg[0xf98b]);
    init();
    reg[0xf4ce] = 19;
    assert(transaction(NULL, NULL, result) != 0 && !reg[0xf98b]);
    init();
    reg[0xf4a3] = 0;
    assert(transaction(NULL, NULL, result) != 0 && !reg[0xf98b]);
    init();
    stuck_ack = true;
    assert(transaction(NULL, NULL, result) == RESUME && !reg[RESET]);
    init();
    drop_reset = true;
    assert(transaction(NULL, NULL, result) == RECOVERY && !erases && !reads);
    init();
    no_ack = true;
    assert(transaction(NULL, NULL, result) != 0 && !reads && !erases);
    init();
    fail_delay = 5;
    assert(transaction(before, after, result) == HANDSHAKE);
    assert(!reg[RESET] && !reg[CFG] && !reads && !erases && !programs);
    init();
    fail_delay = 1000;
    assert(transaction(before, after, result) == RESUME);
    assert(!reg[RESET] && !reg[CFG] && !reg[ACK] && !reads && !erases && !programs);
    init();
    fail_delay = 1000;
    stuck_ack = true;
    assert(transaction(before, after, result) == RESUME);
    assert(!reg[RESET] && reg[ACK] && ticks < 3100 && !reads && !erases && !programs);
    init();
    bad_read = true;
    assert(transaction(NULL, NULL, result) != 0 && !erases && !reg[0xff14]);
    init();
    reg[0xfa9a] = 'B';
    assert(transaction(NULL, NULL, result) == IDENTITY && !reg[0xf98b]);
    init();
    reg[0xfa9d] = 0xff;
    assert(transaction(NULL, NULL, result) == IDENTITY && !reg[0xf98b]);
    init();
    reg[0xf4ce] = 101;
    assert(transaction(NULL, NULL, result) == POWER && !reg[0xf98b]);
    init();
    reg[0xf4ce] = 50;
    assert(transaction(NULL, NULL, result) == OK);
    puts("PASS: double dump, ID, power, handshake and unstable read");

    init();
    assert(transaction(before, after, result) == OK);
    assert(erases == 2 && programs == 2 && reads >= 3 * SIZE && !memcmp(chip, after, SIZE));
    assert(!reg[RESET] && !reg[CFG]);
    init();
    assert(transaction(before, before, result) == OK && !erases);
    init();
    chip[0x1ffff] ^= 1;
    assert(transaction(before, after, result) == BACKUP && !erases);
    init();
    after[0x1fff] ^= 1;
    assert(transaction(before, after, result) == RANGE && !reg[MAIL] && !reads);
    init();
    after[END] ^= 1;
    assert(transaction(before, after, result) == RANGE && !reads);
    init();
    reg[0xfe9e] = 16;
    assert(transaction(before, after, result) == STATE && !erases);
    init();
    reg[0xfe9e] = 16;
    reg[0xff1e] = 0x1f;
    reg[0xfc22] = 0x40;
    assert(transaction(before, after, result) == OK && programs == 2 && !memcmp(chip, after, SIZE));
    assert(reg[0xff1d] == 0 && reg[0xff1e] == 0x1f && reg[0xfc22] == 0x40);
    init();
    reg[0xfe9e] = 16;
    reg[0xff1e] = 0x1f;
    reg[0xfc22] = 0x40;
    trip = true;
    assert(transaction(before, after, result) == RECOVERY && reg[RESET]);
    assert(reg[0xff1d] == 0 && reg[0xff1e] == 0x1f && reg[0xfc22] == 0x40);
    init();
    faults = 1;
    assert(transaction(before, after, result) == RESTORED);
    assert(!memcmp(chip, before, SIZE) && !reg[RESET] && !reg[CFG]);
    init();
    faults = 1;
    corrupt_future = true;
    assert(transaction(before, after, result) == RECOVERY && reg[RESET]);
    assert(erases == 1 && programs == 1 && chip[END - 1] != before[END - 1]);
    init();
    faults = 5;
    assert(transaction(before, after, result) == RECOVERY && reg[RESET]);
    init();
    trip = true;
    assert(transaction(before, after, result) == RECOVERY && erases == 1 && reg[RESET]);
    init();
    lost = true;
    assert(transaction(before, after, result) == RECOVERY && erases == 1);
    init();
    reg[MAIL] = 1;
    assert(transaction(before, after, result) == OCCUPIED && !reads);
    init();
    for (unsigned i = FIRST; i < END; i++)
        if (i != 0x4005)
            after[i] ^= 0x5a;
    assert(transaction(before, after, result) == OK && programs == 864 && erases == 864);
    assert(!memcmp(chip, after, SIZE));
    puts("PASS: changed pages, both boundaries, 864-page write, readback, rollback and faults");
}
#endif
