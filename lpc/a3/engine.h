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
static bool identity(void) { return get(0xff00) == 0xa3 && get(0xff24) == 4; }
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
    if ((v[1] != 1 && v[1] != '1') || (v[2] != 0 && v[2] != '0'))
        return false;

    return v[0] == 'P' && !memcmp(v + 3, "AAL", 3);
}
static bool power_good(void) {
    unsigned ac = get(0xf4a3);
    return ac != 255 && (ac & 128) && get(0xf4a3) == ac;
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
/* A3 only: FF1E is CHIPID_H until FF1D.2 selects the divider bank.
 * GPIO16 output is disabled. Like the P10 EC's own routines, don't toggle it. */
static unsigned count_erase, count_program;
static uint8_t divider;
static bool can_program(void) {
    return held() && get(0xfe9e) == 0x10 && get(0xed7b) == 1 && !(get(0xfc02) & 64) &&
           !(get(0xfc12) & 64) && !(get(0xff17) & 8) && get(0xf6a7) == 0x19;
}
static bool bank0(void) { return get(0xff1d) == 0 && get(0xff1e) == 0x90 && get(0xff1f) == 0x12; }
static bool select_clock(void) { return can_program() && bank0() && set_checked(0xff1d, 4); }
static bool restore_bank(void) { return set_checked(0xff1d, 0) && bank0(); }
static bool timings_ok(void) {
    if (!can_program() || !bank0())
        return false;
    if (!select_clock())
        return false;
    divider = get(0xff1e);
    bool ok = divider == 0x1f && get(0xff1e) == divider && get(0xff1d) == 4;
    /* Prove both divider values latch before any erase, leave bank zero. */
    if (ok) {
        bool latched = set_checked(0xff1e, 0x30) && set_checked(0xff1e, 0x0f);
        if (!set_checked(0xff1e, 0x1f))
            return false;
        ok = latched;
    }
    return restore_bank() && ok && can_program();
}
#ifndef PROBE_ONLY
static bool start_cycle(bool erase) {
    return select_clock() && get(0xff1e) == 0x1f && get(0xff1d) == 4 &&
           set_checked(0xff1e, erase ? 0x30 : 0x0f);
}
static bool finish_cycle(bool sent) {
    if (!sent || !ready() || !can_program() || get(0xff1d) != 4)
        return false;
    return set_checked(0xff1e, 0x1f) && restore_bank() && can_program();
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
    if (get(0xfea8) != (uint8_t)(a + 127) || get(0xff1d) != 4 || get(0xff1e) != 15)
        return false;
    count_program++;
    put(CMD, 0x70);
    return true;
}
static int program(unsigned a, const uint8_t *src) {
    if (a < FIRST || a >= END || a % PAGE || !can_program())
        return STATE;
    bool sent = start_cycle(true) && address(a);
    if (sent && get(0xff1d) == 4 && get(0xff1e) == 0x30 && can_program()) {
        count_erase++;
        put(CMD, 0x20);
    } else
        return STATE;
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
#endif
static bool unchanged_edges(const uint8_t *a, const uint8_t *b) {
    return !memcmp(a, b, FIRST) && !memcmp(a + END, b + END, SIZE - END);
}
#ifndef PROBE_ONLY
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
    if (memcmp(second, target, SIZE))
        return VERIFY;
    if (snapshot(second))
        return STATE;
    return memcmp(second, target, SIZE) ? VERIFY : OK;
}
#endif
static int transaction(const uint8_t *backup, const uint8_t *target, uint8_t *out) {
    if (!!backup != !!target || (target && (!unchanged_edges(backup, target) ||
                                            target[0x4005] != 9 || backup[0x4005] != 9)))
        return RANGE;
    if (!target || !backup)
        return RANGE;
    if (!bank0() || get(0xf6a7) != 0x18 || (get(0xfc12) & 64) || (get(0xfc02) & 64) ||
        (get(0xff17) & 8))
        return IDENTITY;
#ifndef PROBE_ONLY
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
    if (rc || !target)
        return leave(rc);
    if (memcmp(out, backup, SIZE))
        return leave(BACKUP);
    if (!memcmp(out, target, SIZE))
        return leave(OK);
    if (!power_good())
        return leave(POWER);
    if (!timings_ok() || !can_program()) {
        if (!bank0() && (!held() || get(0xff1d) != 4 ||
                         (divider == 0x1f && !set_checked(0xff1e, 0x1f)) || !restore_bank()))
            return RECOVERY;
        return leave(STATE);
    }
#ifdef PROBE_ONLY
    return leave(OK);
#else
    rc = apply(backup, target, attempted);
    if (!rc)
        return leave(OK);
    if (!count_erase && !count_program && held() && ready()) {
        if (!bank0() && (get(0xff1d) != 4 || !set_checked(0xff1e, 0x1f) || !restore_bank()))
            return RECOVERY;
        return leave(rc);
    }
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