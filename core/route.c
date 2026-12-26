#include "goliath/goliath.h"

const char *gol_kind_name(gol_kind k) {
    static const char *const n[] = {"unknown", "windows", "linux", "bsd",
        "android", "macos", "ios", "rom", "script"};
    return (unsigned)k < GOL_APP_KIND_COUNT ? n[k] : "unknown";
}
const char *gol_arch_name(gol_arch a) {
    static const char *const n[] = {"unknown", "x86", "x86_64", "arm",
        "arm64", "riscv64", "universal"};
    return (unsigned)a <= GOL_ARCH_UNIVERSAL ? n[a] : "unknown";
}
const char *gol_host_name(gol_host h) {
    static const char *const n[] = {"linux", "windows", "macos", "bsd", "bliss"};
    return (unsigned)h < GOL_HOST_COUNT ? n[h] : "unknown";
}
const char *gol_via_name(gol_via v) {
    static const char *const n[] = {"unsupported", "native", "backend", "wsl", "vm"};
    return (unsigned)v <= GOL_VIA_VM ? n[v] : "unsupported";
}

static int same(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}
/* is `word` one of the space-separated words of `list`? */
static int has_word(const char *list, const char *word) {
    while (*list) {
        const char *w = word;
        while (*list == ' ') list++;
        while (*w && *list == *w) { list++; w++; }
        if (!*w && (!*list || *list == ' ')) return 1;
        while (*list && *list != ' ') list++;
    }
    return 0;
}
static void join(char *d, size_t cap, const char *a, const char *b) {
    size_t n = 0;
    while (*a && n + 1 < cap) d[n++] = *a++;
    if (n + 1 < cap) d[n++] = '.';
    while (*b && n + 1 < cap) d[n++] = *b++;
    d[n] = 0;
}

gol_via gol_route(const gol_conf *conf, const gol_app *app, gol_host host,
                  gol_arch harch, char *slot, size_t cap) {
    char key[32], val[64];
    gol_via v;
    if (cap) slot[0] = 0;
    if (app->kind == GOL_APP_UNKNOWN) return GOL_VIA_NONE;
    if (!gol_conf_get(conf, "slots", gol_kind_name(app->kind), slot, cap))
        return GOL_VIA_NONE;
    /* a route for the exact format wins over the route for the kind */
    join(key, sizeof key, gol_host_name(host), app->format);
    if (!app->format[0] || !gol_conf_get(conf, "routes", key, val, sizeof val)) {
        join(key, sizeof key, gol_host_name(host), gol_kind_name(app->kind));
        if (!gol_conf_get(conf, "routes", key, val, sizeof val)) return GOL_VIA_NONE;
    }
    for (v = GOL_VIA_NATIVE; v <= GOL_VIA_VM; v++)
        if (same(val, gol_via_name(v))) break;
    if (v > GOL_VIA_VM) return GOL_VIA_NONE;
    /* a native route with a foreign CPU needs an emulating backend */
    if (v == GOL_VIA_NATIVE && app->arch != GOL_ARCH_UNKNOWN &&
        app->arch != GOL_ARCH_UNIVERSAL && app->arch != harch) {
        join(key, sizeof key, gol_host_name(host), gol_arch_name(harch));
        if ((!gol_conf_get(conf, "arch", key, val, sizeof val) &&
             !gol_conf_get(conf, "arch", gol_arch_name(harch), val, sizeof val)) ||
            !has_word(val, gol_arch_name(app->arch)))
            v = GOL_VIA_BACKEND;
    }
    return v;
}
