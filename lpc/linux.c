#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <openssl/sha.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/io.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#if !defined(__linux__) || !defined(__x86_64__)
#error "Requires x86-64 Linux"
#endif

static unsigned now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        abort();
    return (unsigned)ts.tv_sec * 1000u + (unsigned)(ts.tv_nsec / 1000000);
}
static bool delay_ms(unsigned ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts))
        if (errno != EINTR)
            return false;
    return true;
}
static void select_reg(unsigned addr) {
    outb(addr >> 8, 0xfd61);
    outb(addr, 0xfd62);
}
static uint8_t get(unsigned addr) {
    select_reg(addr);
    return inb(0xfd63);
}
static void put(unsigned addr, uint8_t v) {
    select_reg(addr);
    outb(v, 0xfd63);
}
#include "engine.h"

static uint8_t observed[SIZE];
#ifndef DIAGNOSTIC_DUMP
static uint8_t original[SIZE], target[SIZE];
#endif
static const char *const errors[] = {"verified",
                                     "KB9012 ID or Compal signature mismatch",
#ifdef DIAGNOSTIC_DUMP
                                     "stable AC connection required",
#else
                                     "AC and at least 50% battery required",
#endif
                                     "EC busy or already in programming mode",
                                     "mailbox handshake failed; EC state uncertain",
                                     "flash timeout",
                                     "unsupported clock path or controller state",
                                     "unstable reads",
                                     "backup mismatch",
                                     "invalid image range or marker",
                                     "verification failure",
                                     "write failed, original bytes restored and verified",
                                     "EC state uncertain; external recovery required",
                                     "could not confirm clean EC restart",
                                     "system preflight failed",
                                     "EC transaction succeeded but ioperm cleanup failed"};
static bool read_text(const char *path, char *buf, size_t n) {
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    bool ok = fgets(buf, n, f) && strchr(buf, '\n');
    fclose(f);
    if (ok)
        buf[strcspn(buf, "\n")] = 0;
    return ok;
}
static bool match(const char *path, const char *expected) {
    char buf[128];
    return read_text(path, buf, sizeof buf) && !strcmp(buf, expected);
}
static bool platform(void) {
    const char *pci = "/sys/bus/pci/devices/0000:00:1f.0/config";
    if (!match("/sys/class/dmi/id/sys_vendor", "SAMSUNG") ||
        !match("/sys/class/dmi/id/board_name", "NP350V5C") ||
        !match("/sys/class/dmi/id/product_name", "NP350V5C") ||
        !match("/sys/class/dmi/id/bios_vendor", "coreboot"))
        return false;
    uint8_t cfg[0x94];
    int fd = open(pci, O_RDONLY);
    if (fd < 0)
        return false;
    ssize_t n = read(fd, cfg, sizeof cfg);
    close(fd);
    if (n != sizeof cfg || memcmp(cfg, "\x86\x80\x59\x1e", 4) ||
        memcmp(cfg + 0x2c, "\x4d\x14\xd8\xc0", 4) || !(cfg[4] & 1))
        return false;
    int count = 0;
    for (unsigned i = 0x84; i < sizeof cfg; i += 4) {
        uint32_t v;
        memcpy(&v, cfg + i, 4);
        if (!(v & 1))
            continue;
        if (v == 0x0004fd61)
            count++;
        else if (((v ^ 0xfd60u) & 0xfffcu & ~(v >> 16)) == 0)
            return false;
    }
    return count == 1;
}
static bool service(void) {
    char cmd[4096];
    if (geteuid() != 0 || !read_text("/proc/cmdline", cmd, sizeof cmd))
        return false;
#ifdef DIAGNOSTIC_DUMP
    if (!match("/proc/1/comm", "systemd") ||
        !match("/proc/self/cgroup", "0::/system.slice/kb9012-dump.service") ||
        !match("/sys/class/net/enp2s0/carrier", "1"))
        return false;
#else
    if (getppid() != 1 || !isatty(0) || !isatty(1) || !isatty(2) || !match("/proc/1/comm", "sh"))
        return false;
#endif
    unsigned flags = 0;
    for (char *p = strtok(cmd, " \t"); p; p = strtok(NULL, " \t")) {
        if (!strcmp(p, "--"))
            break;
        if (!strcmp(p, "acpi=off"))
            flags |= 1;
        if (!strcmp(p, "i8042.nokbd"))
            flags |= 2;
        if (!strcmp(p, "i8042.noaux"))
            flags |= 4;
#ifdef DIAGNOSTIC_DUMP
        if (!strcmp(p, "systemd.unit=multi-user.target"))
            flags |= 8;
        else if (!strncmp(p, "systemd.unit=", 13) || !strncmp(p, "init=", 5) ||
                 !strncmp(p, "rdinit=", 7))
            return false;
#else
        if (!strcmp(p, "init=/bin/sh") || !strcmp(p, "rdinit=/bin/sh"))
            flags |= 8;
#endif
    }
    struct stat st;
    if (flags != 15 || stat("/sys/firmware/acpi", &st) == 0 || errno != ENOENT)
        return false;
    /* Linux may still register the platform device with both ports disabled. */
    DIR *ports = opendir("/sys/bus/serio/devices");
    if (!ports)
        return errno == ENOENT && stat("/sys/bus/serio", &st) < 0 && errno == ENOENT;
    errno = 0;
    struct dirent *entry;
    while ((entry = readdir(ports))) {
        if (entry->d_name[0] != '.')
            break;
    }
    bool idle = !entry && !errno;
    closedir(ports);
    return idle;
}
static bool hash(const uint8_t *image, char out[65]) {
    uint8_t sum[SHA256_DIGEST_LENGTH];
    if (!SHA256(image, SIZE, sum))
        return false;
    for (unsigned i = 0; i < sizeof sum; i++)
        snprintf(out + i * 2, 3, "%02x", sum[i]);
    return true;
}
static bool valid(const uint8_t *image) {
    bool seen[256] = {0};
    unsigned count = 0;
    for (unsigned i = FIRST; i < END; i++) {
        count += !seen[image[i]];
        seen[image[i]] = true;
    }
    return count >= 16 && image[0x4005] == 9;
}
static bool load(const char *name, uint8_t *data) {
    int fd = open(name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return false;
    struct stat st;
    bool ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size == SIZE &&
              read(fd, data, SIZE) == SIZE;
    close(fd);
    return ok && valid(data);
}
static bool output_ready(const char *path) {
    struct stat st;
    if (!*path || path[strlen(path) - 1] == '/' || !lstat(path, &st) || errno != ENOENT)
        return false;
    char *copy = strdup(path);
    if (!copy)
        return false;
    bool ok = faccessat(AT_FDCWD, dirname(copy), W_OK | X_OK, AT_EACCESS) == 0;
    free(copy);
    return ok;
}
static bool save(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0)
        return false;
    bool ok = write(fd, observed, SIZE) == SIZE && fsync(fd) == 0;
    if (close(fd))
        return false;
    return ok && load(path, second) && !memcmp(observed, second, SIZE);
}
static int run(bool writing) {
    if (!service() || !platform())
        return SYSTEM;
    /* Warm up libc and the vDSO before the critical section. */
    (void)now_ms();
    if (!delay_ms(1))
        return SYSTEM;
    int lock = open("/dev/port", O_RDONLY | O_CLOEXEC);
    if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
        return SYSTEM;
    sigset_t mask;
    sigfillset(&mask);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) || mlockall(MCL_CURRENT | MCL_FUTURE) ||
        ioperm(0xfd61, 3, 1))
        return SYSTEM;
#ifdef DIAGNOSTIC_DUMP
    int rc = writing ? RANGE : transaction(NULL, NULL, observed);
#else
    int rc = transaction(writing ? original : NULL, writing ? target : NULL, observed);
#endif
    if (ioperm(0xfd61, 3, 0) && !rc)
        return IO_CLEANUP;
    return rc;
}
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "check")) {
        bool env = service(), board = platform();
#ifdef DIAGNOSTIC_DUMP
        printf("EC Diagnostics (dump only): %s\nDMI/PCI: %s\n", env ? "OK" : "not ready",
#else
        printf("Service boot: %s\nDMI/PCI: %s\n", env ? "OK" : "not ready",
#endif
               board ? "OK" : "unsupported or unreadable");
        return env && board ? 0 : 1;
    }
#ifdef DIAGNOSTIC_DUMP
    if (argc != 6 || strcmp(argv[1], "dump") || strcmp(argv[2], "LA-8861P") ||
        strcmp(argv[3], "--recovery-ready") || strcmp(argv[4], "--ac-only")) {
        fputs("Usage: kb9012-diag check | dump LA-8861P --recovery-ready --ac-only NEWFILE\n",
              stderr);
        return 2;
    }
    char hex[65];
    const bool writing = false, dump = true;
    const char *output = argv[5];
    if (!output_ready(output)) {
#else
    const char *output = argc == 5 ? argv[4] : NULL;
    bool plan = argc == 4 && !strcmp(argv[1], "plan");
    bool writing = argc == 7 && !strcmp(argv[1], "flash");
    bool dump = argc == 5 && !strcmp(argv[1], "dump");
    if (!plan && ((!writing && !dump) || strcmp(argv[2], "LA-8861P") ||
                  strcmp(argv[3], "--recovery-ready"))) {
        fprintf(stderr,
                "Usage: kb9012-lpc check\n       kb9012-lpc plan BACKUP CANDIDATE\n"
                "       kb9012-lpc dump LA-8861P --recovery-ready NEWFILE\n"
                "       kb9012-lpc flash LA-8861P --recovery-ready BACKUP CANDIDATE TARGET_SHA256\n"
                "Experimental. Both hardware operations stop the EC. Service boot only.\n");
        return 2;
    }
    char hex[65];
    if (plan || writing) {
        unsigned offset = plan ? 2 : 4;
        if (!load(argv[offset], original) || !load(argv[offset + 1], target)) {
            fputs("Need two raw 128 KiB EC images with marker 09 at 0x4005\n", stderr);
            return 1;
        }
        memcpy(target, original, FIRST);
        memcpy(target + END, original + END, SIZE - END);
        if (!hash(target, hex))
            return 1;
        printf("Target SHA256: %s\n", hex);
        if (plan)
            return 0;
        if (strcmp(hex, argv[6])) {
            fputs("Wrong confirmation hash\n", stderr);
            return 1;
        }
    } else if (!output_ready(output)) {
#endif
        fputs("Need a new writable output path\n", stderr);
        return 1;
    }
    puts("Experimental LPC operation: do not disconnect power or interrupt.");
    if (fflush(stdout))
        return 1;
    int rc = run(writing);
    if (rc) {
        fprintf(stderr, "LPC: %s (status %d). See service guide.\n", errors[rc], rc);
        return rc;
    }
    if (dump && (!valid(observed) || !save(output) || !hash(observed, hex))) {
        fputs("Invalid EC image or failed backup; do not use output\n", stderr);
        return 1;
    }
    printf("%s: %s; EC acknowledged restart\n", dump ? "Double-read backup" : "Verified target",
           hex);
    return 0;
}
