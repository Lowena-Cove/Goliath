#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "goliath/goliath.h"

static int fails;
#define CHECK(x) do { if (!(x)) { fails++; fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static gol_conf conf;
static unsigned char b[4096];
static size_t len;
static void reset(size_t n) { memset(b, 0, sizeof b); len = n; }
static void le16(size_t o, unsigned v) { b[o] = v & 255; b[o + 1] = (v >> 8) & 255; }
static void le32(size_t o, unsigned long v) { le16(o, v & 0xffff); le16(o + 2, (v >> 16) & 0xffff); }
static void be32(size_t o, unsigned long v) { b[o] = v >> 24; b[o+1] = v >> 16; b[o+2] = v >> 8; b[o+3] = v; }

static gol_app expect(const char *name, gol_kind k, const char *fmt, gol_arch a, const char *sys, int line) {
    gol_app o;
    gol_detect_mem(&conf, name, b, len, &o);
    if (o.kind != k || strcmp(o.format, fmt) || o.arch != a || strcmp(o.system, sys)) {
        fails++;
        fprintf(stderr, "FAIL line %d: got %s/%s/%s/%s\n", line, gol_kind_name(o.kind),
                o.format, gol_arch_name(o.arch), o.system);
    }
    return o;
}
#define EXPECT(n, k, f, a, s) expect(n, k, f, a, s, __LINE__)

static void pe(unsigned machine) {
    reset(512); b[0] = 'M'; b[1] = 'Z'; le32(60, 128);
    memcpy(b + 128, "PE\0\0", 4); le16(132, machine);
}
static void elf64(unsigned machine, unsigned osabi) {
    reset(512); memcpy(b, "\x7f" "ELF", 4); b[4] = 2; b[5] = 1; b[7] = (unsigned char)osabi;
    le16(18, machine);
}
static void macho64(size_t at, unsigned long cpu, unsigned cmd, unsigned platform) {
    le32(at, 0xfeedfacfUL); le32(at + 4, cpu); le32(at + 16, 1);
    le32(at + 32, cmd); le32(at + 36, 24); le32(at + 40, platform);
}
/* one-entry zip: local header magic + central directory + end record */
static void zip(const char *entry) {
    size_t n = strlen(entry), cd = 64;
    reset(cd + 46 + n + 22);
    memcpy(b, "PK\3\4", 4);
    memcpy(b + cd, "PK\1\2", 4); le16(cd + 28, (unsigned)n); memcpy(b + cd + 46, entry, n);
    memcpy(b + cd + 46 + n, "PK\5\6", 4);
    le16(cd + 46 + n + 10, 1); le32(cd + 46 + n + 16, (unsigned long)cd);
}

int main(int argc, char **argv) {
    gol_app a;
    char be[32];
    size_t i;
    static char ini[65536];
    FILE *f = fopen(argc > 1 ? argv[1] : "data/defaults.ini", "rb");
    if (!f) return 2;
    gol_conf_add(&conf, ini, fread(ini, 1, sizeof ini, f));
    fclose(f);

    pe(0x8664); EXPECT("a.exe", GOL_APP_WINDOWS, "pe", GOL_ARCH_X86_64, "");
    pe(0x14c);  EXPECT("a", GOL_APP_WINDOWS, "pe", GOL_ARCH_X86, "");
    pe(0xaa64); EXPECT("a.exe", GOL_APP_WINDOWS, "pe", GOL_ARCH_ARM64, "");
    reset(64); b[0] = 'M'; b[1] = 'Z'; EXPECT("a.exe", GOL_APP_WINDOWS, "dos", GOL_ARCH_X86, "");
    elf64(62, 0);  EXPECT("a", GOL_APP_LINUX, "elf", GOL_ARCH_X86_64, "");
    elf64(183, 3); EXPECT("a", GOL_APP_LINUX, "elf", GOL_ARCH_ARM64, "");
    elf64(62, 9);  EXPECT("a", GOL_APP_BSD, "elf", GOL_ARCH_X86_64, "freebsd");
    /* NetBSD binaries use OSABI 0 and identify themselves with a note */
    elf64(62, 0); le32(32, 64); le16(54, 56); le16(56, 1);
    le32(64, 4); le32(72, 128); le32(96, 28);
    le32(128, 7); le32(132, 4); memcpy(b + 140, "NetBSD", 7);
    EXPECT("a", GOL_APP_BSD, "elf", GOL_ARCH_X86_64, "netbsd");

    reset(256); macho64(0, 0x0100000c, 0x32, 1); EXPECT("a", GOL_APP_MACOS, "macho", GOL_ARCH_ARM64, "");
    reset(256); macho64(0, 0x0100000c, 0x32, 2); EXPECT("a", GOL_APP_IOS, "macho", GOL_ARCH_ARM64, "");
    reset(256); macho64(0, 0x01000007, 0x25, 0); EXPECT("a", GOL_APP_IOS, "macho", GOL_ARCH_X86_64, "");
    reset(1024); memcpy(b, "\xca\xfe\xba\xbe", 4); be32(4, 2); be32(16, 512);
    macho64(512, 0x01000007, 0x32, 1); EXPECT("a", GOL_APP_MACOS, "macho", GOL_ARCH_UNIVERSAL, "");
    reset(64); memcpy(b, "\xca\xfe\xba\xbe", 4); be32(4, 61);
    EXPECT("A.class", GOL_APP_UNKNOWN, "", GOL_ARCH_UNKNOWN, "");

    zip("AndroidManifest.xml"); EXPECT("x.bin", GOL_APP_ANDROID, "apk", GOL_ARCH_UNKNOWN, "");
    zip("Payload/A.app/");      EXPECT("x.zip", GOL_APP_IOS, "ipa", GOL_ARCH_UNKNOWN, "");
    zip("BundleConfig.pb");     EXPECT("x.aab", GOL_APP_ANDROID, "aab", GOL_ARCH_UNKNOWN, "");
    zip("readme.txt");          EXPECT("x.zip", GOL_APP_UNKNOWN, "", GOL_ARCH_UNKNOWN, "");

    reset(512); memcpy(b, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8);
    EXPECT("setup.MSI", GOL_APP_WINDOWS, "msi", GOL_ARCH_UNKNOWN, "");
    EXPECT("letter.doc", GOL_APP_UNKNOWN, "", GOL_ARCH_UNKNOWN, "");
    reset(32); memcpy(b, "#!/bin/sh\n", 10); EXPECT("x", GOL_APP_SCRIPT, "script", GOL_ARCH_UNKNOWN, "");
    reset(32); memcpy(b, "@echo off\n", 10); EXPECT("x.bat", GOL_APP_WINDOWS, "batch", GOL_ARCH_UNKNOWN, "");
    reset(512); memcpy(b, "NES\x1a", 4); EXPECT("x", GOL_APP_ROM, "rom", GOL_ARCH_UNKNOWN, "nes");
    reset(512); memcpy(b + 0x104, "\xce\xed\x66\x66\xcc\x0d\x00\x0b", 8);
    EXPECT("x.bin", GOL_APP_ROM, "rom", GOL_ARCH_UNKNOWN, "gb");
    b[0x143] = 0x80; EXPECT("x.bin", GOL_APP_ROM, "rom", GOL_ARCH_UNKNOWN, "gbc");
    reset(512); memcpy(b + 0x100, "SEGA", 4); EXPECT("x.bin", GOL_APP_ROM, "rom", GOL_ARCH_UNKNOWN, "genesis");
    reset(512); EXPECT("Mario.SFC", GOL_APP_ROM, "rom", GOL_ARCH_UNKNOWN, "snes");
    reset(0); EXPECT("empty", GOL_APP_UNKNOWN, "", GOL_ARCH_UNKNOWN, "");

    /* routing */
    memset(&a, 0, sizeof a); a.kind = GOL_APP_WINDOWS;
    CHECK(gol_route(&conf, &a, GOL_HOST_LINUX, GOL_ARCH_X86_64, be, sizeof be) == GOL_VIA_BACKEND && !strcmp(be, "windows"));
    CHECK(gol_route(&conf, &a, GOL_HOST_WINDOWS, GOL_ARCH_X86_64, be, sizeof be) == GOL_VIA_NATIVE);
    CHECK(gol_route(&conf, &a, GOL_HOST_BLISS, GOL_ARCH_X86, be, sizeof be) == GOL_VIA_NONE);
    a.kind = GOL_APP_LINUX; a.arch = GOL_ARCH_X86;
    CHECK(gol_route(&conf, &a, GOL_HOST_BLISS, GOL_ARCH_X86, be, sizeof be) == GOL_VIA_NATIVE);
    CHECK(gol_route(&conf, &a, GOL_HOST_LINUX, GOL_ARCH_X86_64, be, sizeof be) == GOL_VIA_NATIVE);
    a.arch = GOL_ARCH_ARM64;
    CHECK(gol_route(&conf, &a, GOL_HOST_LINUX, GOL_ARCH_X86_64, be, sizeof be) == GOL_VIA_BACKEND);
    CHECK(gol_route(&conf, &a, GOL_HOST_WINDOWS, GOL_ARCH_X86_64, be, sizeof be) == GOL_VIA_WSL);
    a.kind = GOL_APP_BSD;
    CHECK(gol_route(&conf, &a, GOL_HOST_LINUX, GOL_ARCH_X86_64, be, sizeof be) == GOL_VIA_VM);
    a.kind = GOL_APP_IOS;
    CHECK(gol_route(&conf, &a, GOL_HOST_LINUX, GOL_ARCH_X86_64, be, sizeof be) == GOL_VIA_BACKEND);

    /* everything is overridable by a later layer */
    {
        gol_conf c2 = conf;
        static const char over[] = "[routes]\nbliss.windows = backend\n[extensions]\nxyz = snes\n"
                                   "[arch]\nx86_64 = x86_64\n";
        gol_conf_add(&c2, over, sizeof over - 1);
        a.kind = GOL_APP_WINDOWS; a.arch = GOL_ARCH_X86;
        CHECK(gol_route(&c2, &a, GOL_HOST_BLISS, GOL_ARCH_X86, be, sizeof be) == GOL_VIA_BACKEND);
        a.kind = GOL_APP_LINUX;
        CHECK(gol_route(&c2, &a, GOL_HOST_LINUX, GOL_ARCH_X86_64, be, sizeof be) == GOL_VIA_BACKEND);
        CHECK(!gol_detect_mem(&c2, "game.XYZ", "data", 4, &a) && !strcmp(a.system, "snes"));
    }

    /* hostile input: truncations and random corruption must never crash */
    {
        unsigned seed = 1;
        static const char *const names[] = {"a.exe", "a.apk", "a", "a.msi"};
        for (i = 0; i < 40000; i++) {
            size_t j;
            switch (i % 5) {
            case 0: pe(0x8664); break;
            case 1: elf64(62, 0); le32(32, 64); le16(54, 56); le16(56, 1); le32(64, 4); le32(72, 128); le32(96, 200); break;
            case 2: reset(1024); memcpy(b, "\xca\xfe\xba\xbe", 4); be32(4, 2); be32(16, 512); macho64(512, 7, 0x32, 2); break;
            case 3: zip("AndroidManifest.xml"); break;
            default: reset(1024); macho64(0, 12, 0x32, 1); break;
            }
            for (j = 0; j < 6; j++) {
                seed = seed * 1103515245u + 12345u;
                b[(seed >> 8) % len] = (unsigned char)(seed >> 3);
            }
            if (i % 7 == 0) len = (seed >> 5) % len;
            gol_detect_mem(&conf, names[i % 4], b, len, &a);
        }
    }
    printf("%s (%d failures)\n", fails ? "FAILED" : "ok", fails);
    return fails != 0;
}
