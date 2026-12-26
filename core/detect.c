#include "goliath/goliath.h"

/* Local helpers: the core must link without libc. */
static int eq(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    while (n--) if (*x++ != *y++) return 0;
    return 1;
}
static size_t len_(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static void cpy(char *d, const char *s, size_t cap) {
    size_t i = 0;
    while (i + 1 < cap && s[i]) { d[i] = s[i]; i++; }
    d[i] = 0;
}
static char low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int has_ext(const char *name, const char *ext) {
    size_t n = len_(name), e = len_(ext), i;
    while (n && (name[n - 1] == '/' || name[n - 1] == '\\')) n--;
    if (n <= e || name[n - e - 1] != '.') return 0;
    for (i = 0; i < e; i++) if (low(name[n - e + i]) != ext[i]) return 0;
    return 1;
}
static uint16_t rd16(const uint8_t *p, int be) {
    return (uint16_t)(be ? (p[0] << 8 | p[1]) : (p[1] << 8 | p[0]));
}
static uint32_t rd32(const uint8_t *p, int be) {
    return be ? ((uint32_t)rd16(p, 1) << 16 | rd16(p + 2, 1))
              : ((uint32_t)rd16(p + 2, 0) << 16 | rd16(p, 0));
}
static uint64_t rd64(const uint8_t *p, int be) {
    return be ? ((uint64_t)rd32(p, 1) << 32 | rd32(p + 4, 1))
              : ((uint64_t)rd32(p + 4, 0) << 32 | rd32(p, 0));
}

typedef struct { gol_read_fn read; void *ctx; uint64_t size; } src_t;
static int get(src_t *s, uint64_t off, void *buf, size_t n) {
    if (off > s->size || n > s->size - off) return 0;
    return s->read(s->ctx, off, buf, n) == n;
}
static int set(gol_app *o, gol_kind k, gol_arch a, const char *fmt, const char *sys) {
    o->kind = k; o->arch = a;
    cpy(o->format, fmt, sizeof o->format);
    cpy(o->system, sys, sizeof o->system);
    return 0;
}

/* ---- PE ------------------------------------------------------------- */
static int detect_pe(src_t *s, gol_app *o) {
    uint8_t h[64], pe[6];
    gol_arch a = GOL_ARCH_UNKNOWN;
    uint32_t off;
    if (!get(s, 0, h, 64)) return set(o, GOL_APP_WINDOWS, GOL_ARCH_X86, "dos", "");
    off = rd32(h + 60, 0);
    if (!get(s, off, pe, 6) || !eq(pe, "PE\0\0", 4))
        return set(o, GOL_APP_WINDOWS, GOL_ARCH_X86, "dos", "");
    switch (rd16(pe + 4, 0)) {
    case 0x014c: a = GOL_ARCH_X86; break;
    case 0x8664: a = GOL_ARCH_X86_64; break;
    case 0x01c0: case 0x01c4: a = GOL_ARCH_ARM; break;
    case 0xaa64: a = GOL_ARCH_ARM64; break;
    }
    return set(o, GOL_APP_WINDOWS, a, "pe", "");
}

/* ---- ELF ------------------------------------------------------------ */
static const char *bsd_from_note_name(const uint8_t *n, uint32_t len) {
    if (len >= 8 && eq(n, "FreeBSD", 8)) return "freebsd";
    if (len >= 7 && eq(n, "NetBSD", 7)) return "netbsd";
    if (len >= 8 && eq(n, "OpenBSD", 8)) return "openbsd";
    return 0;
}

static int detect_elf(src_t *s, gol_app *o) {
    uint8_t h[64], ph[56], nh[12], nm[8];
    int is64, be, i;
    uint64_t phoff;
    uint16_t phentsize, phnum;
    gol_arch a = GOL_ARCH_UNKNOWN;
    if (!get(s, 0, h, 52)) return -1;
    is64 = h[4] == 2; be = h[5] == 2;
    if (is64 && !get(s, 0, h, 64)) return -1;
    switch (rd16(h + 18, be)) {
    case 3: a = GOL_ARCH_X86; break;
    case 62: a = GOL_ARCH_X86_64; break;
    case 40: a = GOL_ARCH_ARM; break;
    case 183: a = GOL_ARCH_ARM64; break;
    case 243: a = is64 ? GOL_ARCH_RISCV64 : GOL_ARCH_UNKNOWN; break;
    }
    if (h[7] == 9) return set(o, GOL_APP_BSD, a, "elf", "freebsd");
    if (h[7] == 2) return set(o, GOL_APP_BSD, a, "elf", "netbsd");
    if (h[7] == 12) return set(o, GOL_APP_BSD, a, "elf", "openbsd");
    phoff = is64 ? rd64(h + 32, be) : rd32(h + 28, be);
    phentsize = rd16(h + (is64 ? 54 : 42), be);
    phnum = rd16(h + (is64 ? 56 : 44), be);
    if (phentsize >= (is64 ? 56 : 32)) {
        for (i = 0; i < phnum && i < 64; i++) {
            uint64_t off, sz, p = 0;
            int guard = 0;
            if (!get(s, phoff + (uint64_t)i * phentsize, ph, is64 ? 56 : 32)) break;
            if (rd32(ph, be) != 4 /* PT_NOTE */) continue;
            off = is64 ? rd64(ph + 8, be) : rd32(ph + 4, be);
            sz = is64 ? rd64(ph + 32, be) : rd32(ph + 16, be);
            if (off > s->size || sz > s->size - off) continue;
            while (p + 12 <= sz && guard++ < 32) {
                uint32_t namesz, descsz;
                const char *flavour;
                if (!get(s, off + p, nh, 12)) break;
                namesz = rd32(nh, be); descsz = rd32(nh + 4, be);
                if (namesz > sz || descsz > sz) break;
                if (namesz && namesz <= 8 && get(s, off + p + 12, nm, namesz)) {
                    flavour = bsd_from_note_name(nm, namesz);
                    if (flavour) return set(o, GOL_APP_BSD, a, "elf", flavour);
                }
                p += 12 + (((uint64_t)namesz + 3) & ~3ull) + (((uint64_t)descsz + 3) & ~3ull);
            }
        }
    }
    return set(o, GOL_APP_LINUX, a, "elf", "");
}

/* ---- Mach-O --------------------------------------------------------- */
static gol_arch mach_cpu(uint32_t c) {
    switch (c) {
    case 7: return GOL_ARCH_X86;
    case 0x01000007: return GOL_ARCH_X86_64;
    case 12: return GOL_ARCH_ARM;
    case 0x0100000c: return GOL_ARCH_ARM64;
    }
    return GOL_ARCH_UNKNOWN;
}

static int detect_thin_macho(src_t *s, uint64_t base, gol_app *o) {
    uint8_t h[32], lc[12];
    uint32_t magic, ncmds, i;
    int be, is64;
    uint64_t p;
    gol_arch a;
    gol_kind k = GOL_APP_MACOS;
    if (!get(s, base, h, 28)) return -1;
    magic = rd32(h, 0);
    if (magic == 0xfeedface || magic == 0xfeedfacf) be = 0;
    else if (magic == 0xcefaedfe || magic == 0xcffaedfe) be = 1;
    else return -1;
    is64 = rd32(h, be) == 0xfeedfacf;
    a = mach_cpu(rd32(h + 4, be));
    ncmds = rd32(h + 16, be);
    p = base + (is64 ? 32 : 28);
    for (i = 0; i < ncmds && i < 512; i++) {
        uint32_t cmd, csz;
        if (!get(s, p, lc, 8)) break;
        cmd = rd32(lc, be); csz = rd32(lc + 4, be);
        if (csz < 8) break;
        if (cmd == 0x25) k = GOL_APP_IOS;                 /* VERSION_MIN_IPHONEOS */
        if (cmd == 0x32 && get(s, p, lc, 12)) {           /* BUILD_VERSION */
            uint32_t plat = rd32(lc + 8, be);
            if (plat == 2 || plat == 7) k = GOL_APP_IOS;  /* iOS, iOS simulator */
        }
        p += csz;
    }
    return set(o, k, a, "macho", "");
}

static int detect_fat(src_t *s, gol_app *o) {
    uint8_t h[8], e[32];
    uint32_t n;
    int f64;
    uint64_t off;
    if (!get(s, 0, h, 8)) return -1;
    f64 = h[3] == 0xbf;
    n = rd32(h + 4, 1);
    /* 0xCAFEBABE is also a Java class file; its "count" is a version >= 45. */
    if (n == 0 || n > 30) return -1;
    if (!get(s, 8, e, f64 ? 32 : 20)) return -1;
    off = f64 ? rd64(e + 8, 1) : rd32(e + 8, 1);
    if (detect_thin_macho(s, off, o)) return -1;
    if (n > 1) o->arch = GOL_ARCH_UNIVERSAL;
    return 0;
}

/* ---- ZIP (APK / IPA / AAB) ------------------------------------------ */
static int detect_zip(src_t *s, const char *name, gol_app *o) {
    uint8_t tail[1024], h[46];
    char entry[64];
    uint64_t pos = 0, cd = 0;
    uint32_t count = 0, i;
    int found = 0;
    /* Find End Of Central Directory (comment up to 64K) scanning backwards. */
    {
        uint64_t lo = s->size > 65557 ? s->size - 65557 : 0;
        uint64_t end = s->size;
        while (!found && end >= lo + 22) {
            uint64_t start = end - lo > sizeof tail ? end - sizeof tail : lo;
            size_t n = (size_t)(end - start), j;
            if (!get(s, start, tail, n)) break;
            for (j = n - 21; j-- > 0;) {
                if (eq(tail + j, "PK\5\6", 4)) { pos = start + j; found = 1; break; }
            }
            if (start == lo) break;
            end = start + 21;
        }
    }
    if (found && get(s, pos, tail, 22)) {
        count = rd16(tail + 10, 0);
        cd = rd32(tail + 16, 0);
    }
    for (i = 0; i < count; i++) {
        uint32_t nl, skip;
        size_t n;
        if (!get(s, cd, h, 46) || !eq(h, "PK\1\2", 4)) break;
        nl = rd16(h + 28, 0);
        skip = nl + rd16(h + 30, 0) + rd16(h + 32, 0);
        n = nl < sizeof entry - 1 ? nl : sizeof entry - 1;
        if (!get(s, cd + 46, entry, n)) break;
        entry[n] = 0;
        if (nl == 19 && eq(entry, "AndroidManifest.xml", 19))
            return set(o, GOL_APP_ANDROID, GOL_ARCH_UNKNOWN, "apk", "");
        if (nl > 8 && eq(entry, "Payload/", 8))
            return set(o, GOL_APP_IOS, GOL_ARCH_UNKNOWN, "ipa", "");
        if (nl == 15 && eq(entry, "BundleConfig.pb", 15))
            return set(o, GOL_APP_ANDROID, GOL_ARCH_UNKNOWN, "aab", "");
        cd += 46 + skip;
    }
    if (has_ext(name, "apk")) return set(o, GOL_APP_ANDROID, GOL_ARCH_UNKNOWN, "apk", "");
    if (has_ext(name, "ipa")) return set(o, GOL_APP_IOS, GOL_ARCH_UNKNOWN, "ipa", "");
    return -1;
}

/* ---- ROMs ----------------------------------------------------------- */
static int detect_rom(src_t *s, const gol_conf *conf, const char *name, gol_app *o) {
    static const uint8_t gblogo[8] = {0xce,0xed,0x66,0x66,0xcc,0x0d,0x00,0x0b};
    static const uint8_t gbalogo[8] = {0x24,0xff,0xae,0x51,0x69,0x9a,0xa2,0x21};
    uint8_t h[16];
    const char *sys = 0;
    size_t i;
    if (get(s, 0, h, 16)) {
        if (eq(h, "NES\x1a", 4)) sys = "nes";
        else if (eq(h, "\x80\x37\x12\x40", 4) || eq(h, "\x37\x80\x40\x12", 4) ||
                 eq(h, "\x40\x12\x37\x80", 4)) sys = "n64";
        else if (eq(h, "LYNX", 4)) sys = "lynx";
    }
    if (!sys && get(s, 0x104, h, 8) && eq(h, gblogo, 8)) {
        uint8_t cgb = 0;
        get(s, 0x143, &cgb, 1);
        sys = (cgb & 0x80) ? "gbc" : "gb";
    }
    if (!sys && get(s, 4, h, 8) && eq(h, gbalogo, 8)) sys = "gba";
    if (!sys && get(s, 0x100, h, 4) && eq(h, "SEGA", 4)) sys = "genesis";
    if (!sys) {
        /* extension, lower-cased, looked up in [extensions] */
        char ext[16], val[16];
        size_t n = len_(name), e = n;
        while (e && name[e - 1] != '.' && name[e - 1] != '/' && name[e - 1] != '\\') e--;
        if (e && name[e - 1] == '.' && n - e && n - e < sizeof ext) {
            for (i = 0; i < n - e; i++) ext[i] = low(name[e + i]);
            ext[n - e] = 0;
            if (gol_conf_get(conf, "extensions", ext, val, sizeof val)) {
                /* "console", or "kind:format" for non-ROM types */
                size_t c = 0;
                while (val[c] && val[c] != ':') c++;
                if (!val[c]) return set(o, GOL_APP_ROM, GOL_ARCH_UNKNOWN, "rom", val);
                val[c] = 0;
                for (i = GOL_APP_WINDOWS; i < GOL_APP_KIND_COUNT; i++)
                    if (len_(gol_kind_name((gol_kind)i)) == c && eq(val, gol_kind_name((gol_kind)i), c))
                        return set(o, (gol_kind)i, GOL_ARCH_UNKNOWN, val + c + 1, "");
            }
        }
    }
    if (!sys) return -1;
    return set(o, GOL_APP_ROM, GOL_ARCH_UNKNOWN, "rom", sys);
}

int gol_detect(const gol_conf *conf, const char *name, uint64_t size,
               gol_read_fn read, void *ctx, gol_app *o) {
    src_t s;
    uint8_t m[8] = {0};
    size_t n;
    s.read = read; s.ctx = ctx; s.size = size;
    set(o, GOL_APP_UNKNOWN, GOL_ARCH_UNKNOWN, "", "");
    if (!name) name = "";
    n = size < 8 ? (size_t)size : 8;
    if (n && !get(&s, 0, m, n)) return -1;
    if (m[0] == 'M' && m[1] == 'Z') return detect_pe(&s, o);
    if (eq(m, "\x7f" "ELF", 4)) return detect_elf(&s, o);
    if ((eq(m, "\xca\xfe\xba\xbe", 4) || eq(m, "\xca\xfe\xba\xbf", 4)) && !detect_fat(&s, o))
        return 0;
    if (!detect_thin_macho(&s, 0, o)) return 0;
    if (eq(m, "PK\3\4", 4)) return detect_zip(&s, name, o);
    if (eq(m, "\xd0\xcf\x11\xe0\xa1\xb1\x1a\xe1", 8) && has_ext(name, "msi"))
        return set(o, GOL_APP_WINDOWS, GOL_ARCH_UNKNOWN, "msi", "");
    if (m[0] == '#' && m[1] == '!')
        return set(o, GOL_APP_SCRIPT, GOL_ARCH_UNKNOWN, "script", "");
    if (has_ext(name, "bat") || has_ext(name, "cmd"))
        return set(o, GOL_APP_WINDOWS, GOL_ARCH_UNKNOWN, "batch", "");
    if (has_ext(name, "app")) return set(o, GOL_APP_MACOS, GOL_ARCH_UNKNOWN, "app", "");
    if (has_ext(name, "dmg")) return set(o, GOL_APP_MACOS, GOL_ARCH_UNKNOWN, "dmg", "");
    if (eq(m, "xar!", 4) && has_ext(name, "pkg"))
        return set(o, GOL_APP_MACOS, GOL_ARCH_UNKNOWN, "pkg", "");
    return detect_rom(&s, conf, name, o);
}

typedef struct { const uint8_t *p; size_t n; } mem_t;
static size_t mem_read(void *ctx, uint64_t off, void *buf, size_t len) {
    mem_t *m = ctx;
    size_t i;
    if (off >= m->n) return 0;
    if (len > m->n - (size_t)off) len = m->n - (size_t)off;
    for (i = 0; i < len; i++) ((uint8_t *)buf)[i] = m->p[(size_t)off + i];
    return len;
}
int gol_detect_mem(const gol_conf *conf, const char *name, const void *data,
                   size_t len, gol_app *out) {
    mem_t m;
    m.p = data; m.n = len;
    return gol_detect(conf, name, len, mem_read, &m, out);
}
