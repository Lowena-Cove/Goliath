#include <ctype.h>
#include "app.h"

static size_t file_read(void *ctx, uint64_t off, void *buf, size_t n) {
    FILE *f = ctx;
#ifdef _WIN32
    if (_fseeki64(f, (long long)off, SEEK_SET)) return 0;
#else
    if (fseek(f, (long)off, SEEK_SET)) return 0;
#endif
    return fread(buf, 1, n, f);
}
static uint64_t file_size(FILE *f) {
#ifdef _WIN32
    if (_fseeki64(f, 0, SEEK_END)) return 0;
    return (uint64_t)_ftelli64(f);
#else
    long n;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) < 0) return 0;
    return (uint64_t)n;
#endif
}
int identify_path(const cfg_t *c, const char *path, gol_app *out) {
    FILE *f;
    int r;
    memset(out, 0, sizeof *out);
    if (plat_isdir(path)) {
        /* Only .app bundles are runnable directories. */
        char *info = fmt("%s/Info.plist", path), *mac = fmt("%s/Contents/Info.plist", path);
        size_t n = strlen(path);
        while (n && path[n - 1] == '/') n--;
        r = -1;
        if (n > 4 && !strncmp(path + n - 4, ".app", 4)) {
            out->kind = plat_exists(mac) || !plat_exists(info) ? GOL_APP_MACOS : GOL_APP_IOS;
            strcpy(out->format, "app");
            r = 0;
        }
        free(info); free(mac);
        return r;
    }
    if (!(f = fopen(path, "rb"))) return -1;
    r = gol_detect(&c->core, path, file_size(f), file_read, f, out);
    fclose(f);
    return r;
}

/* Stable per-app identifier: readable basename + FNV-1a of the full path. */
static char *app_id(const char *abs) {
    const char *b = abs, *s;
    uint32_t h = 2166136261u;
    char name[41];
    size_t n = 0;
    for (s = abs; *s; s++) {
        h = (h ^ (unsigned char)*s) * 16777619u;
        if ((*s == '/' || *s == '\\') && s[1]) b = s + 1;
    }
    for (; *b && n < sizeof name - 1; b++)
        name[n++] = isalnum((unsigned char)*b) || *b == '.' || *b == '-' ? *b : '_';
    name[n] = 0;
    return fmt("%s-%08x", name, h);
}

static char *replace(char *s, const char *what, const char *with) {
    char *p, *r;
    size_t at = 0;
    while ((p = strstr(s + at, what))) {
        size_t pre = (size_t)(p - s);
        r = fmt("%.*s%s%s", (int)pre, s, with, p + strlen(what));
        at = pre + strlen(with);
        free(s);
        s = r;
    }
    return s;
}

typedef struct { const char *app, *prefix, *root, *core, *sysapp, *arch; } vars_t;
static char *expand(const char *tok, const vars_t *v) {
    char *s = xstrdup(tok);
    s = replace(s, "{prefix}", v->prefix);
    s = replace(s, "{root}", v->root);
    s = replace(s, "{data}", plat_data_dir());
    s = replace(s, "{core}", v->core);
    s = replace(s, "{sysapp}", v->sysapp);
    s = replace(s, "{arch}", v->arch);
    s = replace(s, "{defaults}", cfg_defaults_path());
    {
        char *u = cfg_path();
        s = replace(s, "{config}", u);
        free(u);
    }
    /* last, so that a file path containing braces is never re-expanded */
    s = replace(s, "{app}", v->app);
    return s;
}

/* Prefer the backend's install directory over PATH. */
static char *resolve(const char *prog, const char *root) {
    static const char *const sub[] = {"", "bin/", "files/bin/", "build/"};
    size_t i;
    char *w;
    if (*root && !strchr(prog, '/'))
        for (i = 0; i < 4; i++) {
            char *c = fmt("%s/%s%s", root, sub[i], prog);
            if ((w = plat_which(c))) { free(c); return w; }
            free(c);
        }
    if ((w = plat_which(prog))) return w;
    if (!strcmp(prog, "goliath-retro")) {
        char *d = plat_self_dir(), *c = fmt("%s/goliath-retro", d);
        w = plat_which(c);
        free(c); free(d);
        return w;
    }
    return NULL;
}

int plan_build(const cfg_t *c, const char *path, const char *backend,
               char **args, int nargs, plan_t *p, char **err) {
    char *abs = plat_abspath(path), *id, *prefix, *sec, *core = NULL, *key, *env;
    const char *cmd, *root, *e;
    char slot[32];
    list_t tok = {0};
    vars_t v;
    size_t i;
    int j;
    memset(p, 0, sizeof *p);
    if (!abs) { *err = fmt("no such file: %s", path); return -1; }
    if (identify_path(c, abs, &p->app)) { *err = fmt("unrecognised file type: %s", path); return -1; }
    p->via = gol_route(&c->core, &p->app, plat_host(), plat_arch(), slot, sizeof slot);
    if (!backend) {
        sec = fmt("app.%s", abs);
        backend = cfg_get(c, sec, "backend");
        free(sec);
    }
    if (!backend) {
        backend = be_default(c, slot);
        if (p->app.kind == GOL_APP_LINUX && p->via == GOL_VIA_BACKEND &&
            plat_host() == GOL_HOST_LINUX) backend = be_default(c, "linux.foreign");
    }
    p->backend = xstrdup(backend);
    /* A user-supplied backend for this slot overrides "unsupported". */
    if (p->via == GOL_VIA_NONE) {
        char *s = fmt("backend.%s", backend);
        if (!cfg_get(c, s, "command")) {
            free(s);
            *err = fmt("%s apps are not supported on a %s host; add a custom backend for slot '%s'",
                       gol_kind_name(p->app.kind), gol_host_name(plat_host()), slot);
            return -1;
        }
        free(s);
        p->via = GOL_VIA_BACKEND;
    }
    e = be_get(c, backend, "slot");
    if (!e) { *err = fmt("unknown backend '%s' (see: goliath backend list)", backend); return -1; }
    if (strcmp(e, slot)) {
        *err = fmt("backend '%s' handles %s apps, not %s", backend, e, slot);
        return -1;
    }
    if (p->via == GOL_VIA_NATIVE) {
        /* a script without the executable bit is handed to sh */
        if (p->app.kind == GOL_APP_SCRIPT) {
            char *x = plat_which(abs);
            if (!x) list_add(&p->argv, "/bin/sh");
            free(x);
        }
        list_add(&p->argv, abs);
        for (j = 0; j < nargs; j++) list_add(&p->argv, args[j]);
        return 0;
    }
    if (p->via == GOL_VIA_VM) {
        const char *guest = cfg_get(c, "guests", gol_kind_name(p->app.kind));
        if (!guest) {
            *err = fmt("no guest VM configured for %s apps ([guests] in the config)",
                       gol_kind_name(p->app.kind));
            return -1;
        }
        list_add(&p->argv, "goliath"); list_add(&p->argv, "vm");
        list_add(&p->argv, "exec"); list_add(&p->argv, guest);
        list_add(&p->argv, abs);
        for (j = 0; j < nargs; j++) list_add(&p->argv, args[j]);
        return 0;
    }
    if (p->via == GOL_VIA_WSL) {
        char *w = abs;
        if (isalpha((unsigned char)abs[0]) && abs[1] == ':') {
            char *s;
            w = fmt("/mnt/%c%s", tolower((unsigned char)abs[0]), abs + 2);
            for (s = w; *s; s++) if (*s == '\\') *s = '/';
        }
        list_add(&p->argv, "wsl.exe");
        list_add(&p->argv, "-e");
        if (p->app.kind == GOL_APP_SCRIPT) list_add(&p->argv, "sh");
        else if (p->app.kind != GOL_APP_LINUX) {
            list_add(&p->argv, "goliath"); list_add(&p->argv, "run");
        }
        list_add(&p->argv, w);
        if (p->app.kind != GOL_APP_LINUX && p->app.kind != GOL_APP_SCRIPT && nargs)
            list_add(&p->argv, "--");
        for (j = 0; j < nargs; j++) list_add(&p->argv, args[j]);
        return 0;
    }

    /* GOL_VIA_BACKEND */
    key = fmt("command.%s", p->app.format);
    cmd = be_get(c, backend, key);
    free(key);
    if (!cmd) cmd = be_get(c, backend, "command");
    if (!cmd || !*cmd) { *err = fmt("backend '%s' has no command", backend); return -1; }

    id = app_id(abs);
    prefix = fmt("%s/prefixes/%s/%s", plat_data_dir(), backend, id);
    root = be_get(c, backend, "path");
    if (!root) root = "";
    if (p->app.kind == GOL_APP_ROM) {
        core = core_find(c, p->app.system);
        if (!core) {
            *err = fmt("no libretro core for %s; run: goliath core install %s",
                       p->app.system, p->app.system);
            return -1;
        }
    }
    v.app = abs; v.prefix = prefix; v.root = root; v.core = core ? core : "";
    v.sysapp = fmt("/Volumes/SystemRoot%s", abs);
    v.arch = conf(c, "qemu-arch", gol_arch_name(p->app.arch), gol_arch_name(p->app.arch));
    tokenize(cmd, &tok);
    for (i = 0; i < tok.n; i++) {
        if (!strcmp(tok.v[i], "{args}")) {
            for (j = 0; j < nargs; j++) list_add(&p->argv, args[j]);
        } else {
            char *x = expand(tok.v[i], &v);
            list_add(&p->argv, x);
            free(x);
        }
    }
    env = xstrdup(be_get(c, backend, "env") ? be_get(c, backend, "env") : "");
    for (key = strtok(env, ";"); key; key = strtok(NULL, ";")) {
        char *x = expand(key, &v);
        list_add(&p->env, x);
        free(x);
    }
    if (p->argv.n) {
        char *full = resolve(p->argv.v[0], root);
        if (!full) {
            *err = fmt("'%s' is not installed; run: goliath backend install %s",
                       p->argv.v[0], backend);
            p->via = GOL_VIA_BACKEND;
            return 1; /* plan is complete but the program is missing */
        }
        free(p->argv.v[0]);
        p->argv.v[0] = full;
    }
    free(env); free(prefix); free(id); free(abs);
    return 0;
}
