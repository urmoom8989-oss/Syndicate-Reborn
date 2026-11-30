/*
 * syndicate-patch: prepares the Fortnite executable from an iOS IPA to run on an Apple Silicon Mac.
 * Used by Syndicate for Mac (Installer.swift); built by Mac/build.sh.
 *
 *   syndicate-patch check    <macho>          prints "ok" or "encrypted" (exit 2): an App Store IPA is encrypted
 *                                             (FairPlay) and cannot run anywhere but the device it was bought on.
 *   syndicate-patch catalyst <macho>          marks every arm64 slice as a Mac Catalyst binary (platform 6), the way
 *                                             iPad apps run on the Mac. Older binaries (LC_VERSION_MIN_IPHONEOS) get
 *                                             an LC_BUILD_VERSION in its place.
 *   syndicate-patch inject   <macho> <path>   adds LC_LOAD_DYLIB <path> (the Syndicate redirect library).
 *
 * The code signature is not kept: the installer signs the app again afterwards (codesign -s -).
 * Works on thin arm64 Mach-O files and on fat files (only their arm64 slices are changed).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MH_MAGIC_64 0xfeedfacfu
#define FAT_MAGIC 0xcafebabeu
#define FAT_MAGIC_64 0xcafebabfu
#define CPU_TYPE_ARM64 0x0100000cu

#define LC_SEGMENT_64 0x19u
#define LC_LOAD_DYLIB 0x0cu
#define LC_LOAD_WEAK_DYLIB 0x80000018u
#define LC_ENCRYPTION_INFO_64 0x2cu
#define LC_VERSION_MIN_MACOSX 0x24u
#define LC_VERSION_MIN_IPHONEOS 0x25u
#define LC_BUILD_VERSION 0x32u

#define PLATFORM_MACCATALYST 6u
#define CATALYST_VERSION 0x000e0000u /* 14.0: macOS 11 Big Sur, the first macOS on Apple Silicon */

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t rd32be(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3]; }
static uint64_t rd64be(const uint8_t *p) { return (uint64_t)rd32be(p) << 32 | rd32be(p + 4); }

typedef struct { uint8_t *data; size_t size; } Slice;

static uint8_t *readAll(const char *path, size_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *buf = malloc((size_t)n ? (size_t)n : 1);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    *size = (size_t)n;
    return buf;
}

static int writeAll(const char *path, const uint8_t *data, size_t size) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    int ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}

/* The arm64 slices of the file (a thin file is one slice). Returns how many were found, at most max. */
static int slicesOf(uint8_t *data, size_t size, Slice *out, int max) {
    if (size < 32) return 0;
    uint32_t be = rd32be(data);
    if (be == FAT_MAGIC || be == FAT_MAGIC_64) {
        uint32_t n = rd32be(data + 4);
        int found = 0;
        size_t entry = be == FAT_MAGIC_64 ? 32 : 20;
        for (uint32_t i = 0; i < n && found < max; i++) {
            const uint8_t *a = data + 8 + i * entry;
            if ((size_t)(a - data) + entry > size) break;
            uint32_t cpu = rd32be(a);
            uint64_t off = be == FAT_MAGIC_64 ? rd64be(a + 8) : rd32be(a + 8);
            uint64_t len = be == FAT_MAGIC_64 ? rd64be(a + 16) : rd32be(a + 12);
            if (cpu != CPU_TYPE_ARM64 || off + len > size || len < 32) continue;
            out[found].data = data + off;
            out[found].size = (size_t)len;
            found++;
        }
        return found;
    }
    if (rd32(data) == MH_MAGIC_64 && rd32(data + 4) == CPU_TYPE_ARM64) {
        out[0].data = data;
        out[0].size = size;
        return 1;
    }
    return 0;
}

/* Bytes free between the end of the load commands and the first section's contents. */
static long freeSpace(const Slice *s) {
    uint32_t ncmds = rd32(s->data + 16), sizeofcmds = rd32(s->data + 20);
    if (32 + (uint64_t)sizeofcmds > s->size) return -1;
    uint64_t first = s->size;
    const uint8_t *p = s->data + 32;
    for (uint32_t i = 0; i < ncmds; i++) {
        if ((size_t)(p - s->data) + 8 > 32 + (size_t)sizeofcmds) return -1;
        uint32_t cmd = rd32(p), cmdsize = rd32(p + 4);
        if (cmdsize < 8 || (size_t)(p - s->data) + cmdsize > 32 + (size_t)sizeofcmds) return -1;
        if (cmd == LC_SEGMENT_64 && cmdsize >= 72) {
            uint32_t nsects = rd32(p + 64);
            for (uint32_t k = 0; k < nsects && 72 + (k + 1) * 80 <= cmdsize; k++) {
                const uint8_t *sect = p + 72 + k * 80;
                uint32_t offset = rd32(sect + 48);
                if (offset != 0 && offset < first) first = offset;
            }
        }
        p += cmdsize;
    }
    return (long)first - (long)(32 + sizeofcmds);
}

/* Finds the first load command of one kind; returns its offset from the slice start, or 0. */
static size_t findCommand(const Slice *s, uint32_t want) {
    uint32_t ncmds = rd32(s->data + 16);
    size_t at = 32;
    for (uint32_t i = 0; i < ncmds; i++) {
        uint32_t cmd = rd32(s->data + at), cmdsize = rd32(s->data + at + 4);
        if (cmd == want) return at;
        at += cmdsize;
    }
    return 0;
}

static int isEncrypted(const Slice *s) {
    size_t at = findCommand(s, LC_ENCRYPTION_INFO_64);
    return at && rd32(s->data + at + 16) != 0; /* cryptid */
}

static void fillBuildVersion(uint8_t *cmd, uint32_t sdk) {
    wr32(cmd, LC_BUILD_VERSION);
    wr32(cmd + 4, 24);
    wr32(cmd + 8, PLATFORM_MACCATALYST);
    wr32(cmd + 12, CATALYST_VERSION);
    wr32(cmd + 16, sdk > CATALYST_VERSION ? sdk : CATALYST_VERSION);
    wr32(cmd + 20, 0); /* ntools */
}

/* Marks one slice as Mac Catalyst. Returns 0 when a new load command does not fit before the first section. */
static int catalyst(Slice *s) {
    size_t at = findCommand(s, LC_BUILD_VERSION);
    if (at) {
        wr32(s->data + at + 8, PLATFORM_MACCATALYST);
        if (rd32(s->data + at + 12) < CATALYST_VERSION) wr32(s->data + at + 12, CATALYST_VERSION);
        if (rd32(s->data + at + 16) < CATALYST_VERSION) wr32(s->data + at + 16, CATALYST_VERSION);
        return 1;
    }
    /* LC_VERSION_MIN_IPHONEOS / _MACOSX (16 bytes) becomes LC_BUILD_VERSION (24 bytes): the commands after it move
       8 bytes down, into the free space before the first section. */
    size_t old = findCommand(s, LC_VERSION_MIN_IPHONEOS);
    if (!old) old = findCommand(s, LC_VERSION_MIN_MACOSX);
    uint32_t ncmds = rd32(s->data + 16), sizeofcmds = rd32(s->data + 20);
    long room = freeSpace(s);
    if (room < 0) return 0;
    if (old) {
        uint32_t oldsize = rd32(s->data + old + 4);
        if (oldsize != 16 || room < 8) return 0;
        uint32_t sdk = rd32(s->data + old + 12);
        size_t end = 32 + sizeofcmds;
        memmove(s->data + old + 24, s->data + old + 16, end - (old + 16));
        fillBuildVersion(s->data + old, sdk);
        wr32(s->data + 20, sizeofcmds + 8);
        return 1;
    }
    if (room < 24) return 0;
    fillBuildVersion(s->data + 32 + sizeofcmds, 0);
    wr32(s->data + 16, ncmds + 1);
    wr32(s->data + 20, sizeofcmds + 24);
    return 1;
}

static int hasDylib(const Slice *s, const char *path) {
    uint32_t ncmds = rd32(s->data + 16);
    size_t at = 32;
    for (uint32_t i = 0; i < ncmds; i++) {
        uint32_t cmd = rd32(s->data + at), cmdsize = rd32(s->data + at + 4);
        if ((cmd == LC_LOAD_DYLIB || cmd == LC_LOAD_WEAK_DYLIB) && cmdsize > 24) {
            uint32_t name = rd32(s->data + at + 8);
            if (name < cmdsize && strncmp((const char *)s->data + at + name, path, cmdsize - name) == 0) return 1;
        }
        at += cmdsize;
    }
    return 0;
}

static int inject(Slice *s, const char *path) {
    if (hasDylib(s, path)) return 1;
    size_t len = strlen(path) + 1;
    uint32_t size = (uint32_t)((24 + len + 7) & ~(size_t)7);
    long room = freeSpace(s);
    if (room < (long)size) return 0;
    uint32_t ncmds = rd32(s->data + 16), sizeofcmds = rd32(s->data + 20);
    uint8_t *cmd = s->data + 32 + sizeofcmds;
    memset(cmd, 0, size);
    wr32(cmd, LC_LOAD_DYLIB);
    wr32(cmd + 4, size);
    wr32(cmd + 8, 24);          /* name offset */
    wr32(cmd + 12, 2);          /* timestamp */
    wr32(cmd + 16, 0x00010000); /* current version 1.0 */
    wr32(cmd + 20, 0x00010000); /* compatibility version 1.0 */
    memcpy(cmd + 24, path, len);
    wr32(s->data + 16, ncmds + 1);
    wr32(s->data + 20, sizeofcmds + size);
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 3 || (strcmp(argv[1], "inject") == 0 && argc < 4)) {
        fprintf(stderr, "usage: syndicate-patch check|catalyst <macho> | inject <macho> <dylib path>\n");
        return 64;
    }
    size_t size = 0;
    uint8_t *data = readAll(argv[2], &size);
    if (!data) { fprintf(stderr, "cannot read %s\n", argv[2]); return 66; }
    Slice slices[8];
    int n = slicesOf(data, size, slices, 8);
    if (n == 0) { fprintf(stderr, "%s: no arm64 Mach-O slice\n", argv[2]); free(data); return 65; }
    int status = 0;
    if (strcmp(argv[1], "check") == 0) {
        int encrypted = 0;
        for (int i = 0; i < n; i++) encrypted |= isEncrypted(&slices[i]);
        puts(encrypted ? "encrypted" : "ok");
        status = encrypted ? 2 : 0;
    } else if (strcmp(argv[1], "catalyst") == 0 || strcmp(argv[1], "inject") == 0) {
        int isInject = argv[1][0] == 'i';
        for (int i = 0; i < n; i++)
            if (!(isInject ? inject(&slices[i], argv[3]) : catalyst(&slices[i]))) {
                fprintf(stderr, "%s: not enough room for the new load command\n", argv[2]);
                status = 1;
            }
        if (status == 0 && !writeAll(argv[2], data, size)) { fprintf(stderr, "cannot write %s\n", argv[2]); status = 73; }
        if (status == 0) puts("ok");
    } else {
        fprintf(stderr, "unknown command %s\n", argv[1]);
        status = 64;
    }
    free(data);
    return status;
}
