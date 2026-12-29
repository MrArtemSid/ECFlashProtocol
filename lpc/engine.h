/* Compal LA-8861P only. Included by the native backend and the I/O model.
 * No file I/O, allocation, logging or unbounded polling with the EC stopped.
 */
#define SIZE 0x20000u
#define FIRST 0x2000u
#define END 0x1d000u
#define PAGE 128u
#define RESET 0xff14
#define ACK 0xf554
#define MAIL 0xf982
#define CFG 0xfead
#define CMD 0xfeac
#define DATA 0xfeab
#define MODE 8u
#define BUSY 2u

enum status {
    OK,
    IDENTITY,
    POWER,
    OCCUPIED,
    HANDSHAKE,
    TIMEOUT,
    STATE,
    UNSTABLE,
    BACKUP,
    RANGE,
    VERIFY,
    RESTORED,
    RECOVERY,
    RESUME,
    SYSTEM,
    IO_CLEANUP
};
static uint8_t second[SIZE];
static uint8_t reset_orig, cfg_orig;

static bool wait_for(unsigned address, unsigned mask, unsigned value, unsigned limit) {
    unsigned start = now_ms();
    do {
        if ((get(address) & mask) == value)
            return true;
    } while (now_ms() - start < limit);
    return false;
}
static bool set_checked(unsigned addr, uint8_t value) {
    put(addr, value);
    return get(addr) == value;
}
static bool identity(void) {
#ifdef DIAGNOSTIC_DUMP
    return get(0xff00) == 0xa3 && get(0xff24) == 4;
#else
    return get(0xff00) == 0xc3 && get(0xff24) == 4;
#endif
}
static bool version_ok(void) {
    uint8_t v[10];
    for (unsigned i = 0; i < sizeof v; i++)
        v[i] = get(0xfa97 + i);
    for (unsigned i = 0; i < sizeof v; i++)
        if (v[i] != get(0xfa97 + i))
            return false;
    for (unsigned i = 1; i <= 2; i++)
        if (v[i] > 9 && (v[i] < '0' || v[i] > '9'))
            return false;
    if (memcmp(v + 6, "\0\0\0\0", 4)) {
        if (!v[6] || !strchr(". _-", v[6]))
            return false;
        for (unsigned i = 7; i < sizeof v; i++) {
            uint8_t x = v[i];
            if (!(x <= 9 || (x >= '0' && x <= '9') || (x >= 'A' && x <= 'Z') ||
                  (x >= 'a' && x <= 'z')))
                return false;
        }
    }
#ifdef DIAGNOSTIC_DUMP
    if ((v[1] != 1 && v[1] != '1') || (v[2] != 0 && v[2] != '0'))
        return false;
#endif
    return v[0] == 'P' && !memcmp(v + 3, "AAL", 3);
}
static bool power_good(void) {
    unsigned ac = get(0xf4a3);
#ifdef DIAGNOSTIC_DUMP
    return ac != 255 && (ac & 128) && get(0xf4a3) == ac;
#else
    unsigned charge = get(0xf4ce);
    return ac != 255 && (ac & 128) && charge >= 50 && charge <= 100;
#endif
}
static bool held(void) {
    return identity() && get(RESET) == (reset_orig | 1) && get(CFG) == (cfg_orig | MODE);
}
static bool ready(void) { return !(get(CFG) & BUSY) || wait_for(CFG, BUSY, 0, 100); }
static bool address(unsigned a) {
    return set_checked(0xfeaa, a >> 16) && set_checked(0xfea9, a >> 8) && set_checked(0xfea8, a);
}
static int snapshot(uint8_t *out) {
    for (unsigned a = 0; a < SIZE; a++) {
        if (!(a % PAGE) && !held())
            return STATE;
        if (!(a % 256)) {
            if (!address(a))
                return STATE;
        } else
            put(0xfea8, (uint8_t)a);
        put(CMD, 3);
        if (!ready())
            return TIMEOUT;
        out[a] = get(DATA);
    }
    return held() ? OK : STATE;
}

/* OFBD 0x592c: indexed Compal mailbox, not the keyboard command port.
 * Refuse a non-idle mailbox instead of clearing another owner's request.
 */
static int enter(void) {
    if (!identity() || !version_ok() || get(0xf980) != 0x5a || get(0xf981) != 0xa5)
        return IDENTITY;
    if (!power_good())
        return POWER;
    reset_orig = get(RESET);
    cfg_orig = get(CFG);
    if ((reset_orig & 1) || (cfg_orig & (BUSY | MODE)) || get(MAIL) || get(ACK))
        return OCCUPIED;
    if (!set_checked(MAIL, 1) || !set_checked(0xf98b, 0x59) || !set_checked(0xf98c, 0xf2)) {
        if (get(MAIL) == 1)
            put(MAIL, 0);
        return HANDSHAKE;
    }
    put(MAIL, 3);
    if (!wait_for(MAIL, 255, 1, 500))
        return HANDSHAKE;
    if (!set_checked(MAIL, 0))
        return HANDSHAKE;
    if (!delay_ms(5) || !wait_for(ACK, 255, 0xa5, 1000))
        return HANDSHAKE;
    if (get(RESET) != reset_orig || !identity())
        return HANDSHAKE;
    put(RESET, reset_orig | 1);
    if (!delay_ms(1000) || get(RESET) != (reset_orig | 1) || !identity() || get(CFG) != cfg_orig)
        return RESUME;
    put(CFG, cfg_orig | MODE);
    return held() ? OK : RESUME;
}
static int leave(int rc) {
    if (!ready() || !identity() || get(RESET) != (reset_orig | 1))
        return RECOVERY;
    if (get(CFG) != (cfg_orig | MODE) && get(CFG) != cfg_orig)
        return RECOVERY;
    if (!set_checked(CFG, cfg_orig))
        return RECOVERY;
    put(RESET, reset_orig);
    if (!wait_for(ACK, 255, 0, 3000) || !identity() || get(RESET) != reset_orig)
        return RESUME;
    return rc;
}
#ifndef DIAGNOSTIC_DUMP
/* OFBD 0x5040/0x5130 select alternate timings on some revisions.
 * Only accept a starting state identical to what the vendor restores. */
static uint8_t variant, clock_a, clock_b, gate;
static bool can_program(void) { return held() && get(0xfe9e) == variant; }
static bool timings_ok(void) {
    variant = get(0xfe9e);
    if (variant == 255)
        return false;
    if (!(variant & 16))
        return true;
    clock_a = get(0xff1d);
    clock_b = get(0xff1e);
    gate = get(0xfc22);
    return !(clock_a & 7) && clock_b == 0x1f && (gate & 64) && gate != 255;
}
static bool start_cycle(bool erase) {
    if (!can_program())
        return false;
    if (!(variant & 16))
        return true;
    return set_checked(0xff1d, clock_a | 4) && set_checked(0xff1e, erase ? 0x30 : 0x0f);
}
static bool finish_cycle(bool sent) {
    if (!(variant & 16))
        return sent && ready() && can_program();
    if (!identity() || get(RESET) != (reset_orig | 1))
        return false;
    bool ok = sent && set_checked(0xfc22, gate & ~64) && ready();
    bool r1 = set_checked(0xfc22, gate);
    bool r2 = set_checked(0xff1e, clock_b);
    bool r3 = set_checked(0xff1d, clock_a);
    return ok && r1 && r2 && r3 && can_program();
}
static bool latch_page(unsigned a, const uint8_t *src) {
    put(CMD, 0x80);
    if (!ready() || !can_program() || !address(a))
        return false;
    for (unsigned i = 0; i < PAGE; i++) {
        put(0xfea8, (uint8_t)(a + i));
        put(DATA, src[i]);
        put(CMD, 2);
        if (!ready())
            return false;
    }
    if (!can_program() || get(0xfeaa) != (a >> 16) || get(0xfea9) != ((a >> 8) & 255))
        return false;
    put(CMD, 0x70);
    return true;
}
static int program(unsigned a, const uint8_t *src) {
    if (a < FIRST || a >= END || a % PAGE || !can_program())
        return STATE;
    bool sent = start_cycle(true) && address(a);
    if (sent)
        put(CMD, 0x20);
    if (!finish_cycle(sent))
        return STATE;
    sent = start_cycle(false) && latch_page(a, src);
    if (!finish_cycle(sent) || !address(a))
        return STATE;
    for (unsigned i = 0; i < PAGE; i++) {
        put(0xfea8, (uint8_t)(a + i));
        put(CMD, 3);
        if (!ready())
            return TIMEOUT;
        if (get(DATA) != src[i])
            return VERIFY;
    }
    return OK;
}
static bool unchanged_edges(const uint8_t *a, const uint8_t *b) {
    return !memcmp(a, b, FIRST) && !memcmp(a + END, b + END, SIZE - END);
}
static int apply(const uint8_t *old, const uint8_t *target, bool *attempted) {
    for (unsigned a = FIRST; a < END; a += PAGE) {
        if (!memcmp(old + a, target + a, PAGE))
            continue;
        if (attempted)
            attempted[(a - FIRST) / PAGE] = true;
        int rc = program(a, target + a);
        if (rc)
            return rc;
    }
    if (snapshot(second))
        return STATE;
    return memcmp(second, target, SIZE) ? VERIFY : OK;
}
#endif
static int transaction(const uint8_t *backup, const uint8_t *target, uint8_t *out) {
#ifdef DIAGNOSTIC_DUMP
    if (backup || target)
        return RANGE;
#else
    if (!!backup != !!target || (target && (!unchanged_edges(backup, target) ||
                                            target[0x4005] != 9 || backup[0x4005] != 9)))
        return RANGE;
    bool attempted[(END - FIRST) / PAGE] = {false};
#endif
    int rc = enter();
    if (rc)
        return rc == RESUME ? leave(RESUME) : rc;
    rc = snapshot(out);
    if (!rc)
        rc = snapshot(second);
    if (!rc && memcmp(out, second, SIZE))
        rc = UNSTABLE;
#ifdef DIAGNOSTIC_DUMP
    return leave(rc);
#else
    if (rc || !target)
        return leave(rc);
    if (memcmp(out, backup, SIZE))
        return leave(BACKUP);
    if (!memcmp(out, target, SIZE))
        return leave(OK);
    if (!timings_ok() || !can_program())
        return leave(STATE);
    rc = apply(backup, target, attempted);
    if (!rc)
        return leave(OK);
    /* Do not release reset into an unverified image. Only restore after
     * a repeatable comparison failure with an otherwise healthy interface. */
    if (rc != VERIFY || !can_program() || snapshot(out) || snapshot(second) ||
        memcmp(out, second, SIZE) || !unchanged_edges(backup, out))
        return RECOVERY;
    for (unsigned a = FIRST; a < END; a += PAGE)
        if (!attempted[(a - FIRST) / PAGE] && memcmp(backup + a, out + a, PAGE))
            return RECOVERY;
    if (apply(out, backup, NULL))
        return RECOVERY;
    return leave(RESTORED);
#endif
}
