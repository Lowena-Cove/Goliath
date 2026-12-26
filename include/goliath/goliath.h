/* libgoliath: freestanding C99 core. No libc, no allocation, no syscalls.
 * Used unchanged by the hosted `goliath` app and by the BlissOS kernel. */
#ifndef GOLIATH_H
#define GOLIATH_H
#include <stddef.h>
#include <stdint.h>

#define GOL_VERSION "0.1.0"

typedef enum {
    GOL_APP_UNKNOWN = 0,
    GOL_APP_WINDOWS,   /* PE, MSI, batch */
    GOL_APP_LINUX,     /* ELF (Linux/SysV) */
    GOL_APP_BSD,       /* ELF tagged FreeBSD/NetBSD/OpenBSD */
    GOL_APP_ANDROID,   /* APK */
    GOL_APP_MACOS,     /* Mach-O, .app, .dmg, .pkg */
    GOL_APP_IOS,       /* IPA or iOS Mach-O */
    GOL_APP_ROM,       /* console / legacy hardware image */
    GOL_APP_SCRIPT,    /* #! script */
    GOL_APP_KIND_COUNT
} gol_kind;

typedef enum {
    GOL_ARCH_UNKNOWN = 0, GOL_ARCH_X86, GOL_ARCH_X86_64, GOL_ARCH_ARM,
    GOL_ARCH_ARM64, GOL_ARCH_RISCV64, GOL_ARCH_UNIVERSAL
} gol_arch;

typedef enum {
    GOL_HOST_LINUX = 0, GOL_HOST_WINDOWS, GOL_HOST_MACOS, GOL_HOST_BSD,
    GOL_HOST_BLISS, GOL_HOST_COUNT
} gol_host;

typedef enum {
    GOL_VIA_NONE = 0,  /* cannot run on this host */
    GOL_VIA_NATIVE,    /* host executes it directly */
    GOL_VIA_BACKEND,   /* compatibility backend on the host */
    GOL_VIA_WSL,       /* backend or app inside Windows Subsystem for Linux */
    GOL_VIA_VM         /* guest OS in a virtual machine */
} gol_via;

typedef struct {
    gol_kind kind;
    gol_arch arch;
    char format[16];   /* "pe", "elf", "macho", "apk", "ipa", "nes", ... */
    char system[16];   /* ROM console or BSD flavour, else empty */
} gol_app;

/* Configuration: INI texts, later layers override earlier ones. All policy
 * (routing, architectures, ROM extensions, slots) comes from these. */
#define GOL_CONF_LAYERS 4
typedef struct {
    const char *text[GOL_CONF_LAYERS];
    size_t len[GOL_CONF_LAYERS];
    int n;
} gol_conf;
int gol_conf_add(gol_conf *c, const char *text, size_t len);
/* Copies the value of section.key into out. Returns 1 when found. */
int gol_conf_get(const gol_conf *c, const char *section, const char *key,
                 char *out, size_t cap);

/* Random-access reader over the candidate file. Returns bytes read (0 = EOF). */
typedef size_t (*gol_read_fn)(void *ctx, uint64_t off, void *buf, size_t len);

/* Identify a file from content, using the name only where content is ambiguous.
 * Returns 0 and fills *out when recognised, -1 otherwise. */
int gol_detect(const gol_conf *conf, const char *name, uint64_t size,
               gol_read_fn read, void *ctx, gol_app *out);
int gol_detect_mem(const gol_conf *conf, const char *name, const void *data,
                   size_t len, gol_app *out);

/* How `app` can run on a host. `slot` receives the backend slot name. */
gol_via gol_route(const gol_conf *conf, const gol_app *app, gol_host host,
                  gol_arch host_arch, char *slot, size_t cap);

const char *gol_kind_name(gol_kind k);
const char *gol_arch_name(gol_arch a);
const char *gol_host_name(gol_host h);
const char *gol_via_name(gol_via v);
#endif
