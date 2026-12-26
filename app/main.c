#include "app.h"

static void usage(FILE *f) {
    fputs("Goliath " GOL_VERSION " - run Windows, Linux/BSD, Android, iOS/macOS and console apps\n"
        "  goliath identify [--json] FILE\n"
        "  goliath run [--backend NAME] [--dry-run] FILE [-- ARGS...]\n"
        "  goliath pin FILE NAME | unpin FILE\n"
        "  goliath app add FILE [NAME] | list | remove NAME | associate\n"
        "  goliath backend list [--json] | show NAME | use SLOT NAME\n"
        "  goliath backend add NAME SLOT URL [BASE] | set NAME key=value...\n"
        "  goliath backend install NAME [--yes] | remove NAME\n"
        "  goliath core list | install SYSTEM | set SYSTEM NAME|PATH\n"
        "  goliath vm setup|start|stop|status|exec bsd|linux\n"
        "  goliath doctor | config | gui | --version\n", f);
}

static int cmd_identify(const cfg_t *c, int argc, char **argv) {
    int json = argc && !strcmp(argv[0], "--json"), rc;
    const char *file, *be;
    char slot[32];
    gol_app a;
    gol_via v;
    if (argc != 1 + json) die("usage: goliath identify [--json] FILE");
    file = argv[json];
    if (!plat_exists(file)) die("no such file: %s", file);
    rc = identify_path(c, file, &a);
    v = gol_route(&c->core, &a, plat_host(), plat_arch(), slot, sizeof slot);
    be = *slot ? be_default(c, slot) : "";
    if (json) {
        printf("{\"kind\":\"%s\",\"format\":\"%s\",\"arch\":\"%s\",\"system\":\"%s\","
               "\"via\":\"%s\",\"backend\":\"%s\"}\n", gol_kind_name(a.kind), a.format,
               gol_arch_name(a.arch), a.system, gol_via_name(v), be);
    } else {
        printf("kind    : %s\nformat  : %s\narch    : %s\n", gol_kind_name(a.kind),
               a.format, gol_arch_name(a.arch));
        if (*a.system) printf("system  : %s\n", a.system);
        printf("runs via: %s%s%s\n", gol_via_name(v), *be ? " / " : "", be);
    }
    return rc ? 1 : 0;
}

static int cmd_run(cfg_t *c, int argc, char **argv) {
    const char *backend = NULL, *file = NULL;
    int dry = 0, i, rc, n = 0;
    char **args = calloc((size_t)argc + 1, sizeof *args), *err = NULL;
    plan_t p;
    size_t k;
    for (i = 0; i < argc; i++) {
        if (!file && !strcmp(argv[i], "--backend") && i + 1 < argc) backend = argv[++i];
        else if (!file && !strcmp(argv[i], "--dry-run")) dry = 1;
        else if (!file) file = argv[i];
        else if (!n && !strcmp(argv[i], "--")) {
            while (++i < argc) args[n++] = argv[i];
        } else args[n++] = argv[i];
    }
    if (!file) die("usage: goliath run [--backend NAME] [--dry-run] FILE [-- ARGS...]");
    rc = plan_build(c, file, backend, args, n, &p, &err);
    if (rc < 0) die("%s", err ? err : "cannot run this file");
    if (dry) {
        printf("via     : %s\nbackend : %s\n", gol_via_name(p.via), p.backend);
        for (k = 0; k < p.env.n; k++) printf("env     : %s\n", p.env.v[k]);
        for (k = 0; k < p.argv.n; k++) printf("argv    : %s\n", p.argv.v[k]);
        if (rc) printf("missing : %s\n", err);
        return 0;
    }
    if (rc) die("%s", err);
    if (p.via == GOL_VIA_VM) {
        char *abs = plat_abspath(file);
        return vm_run(c, p.argv.v[3], abs, args, n);
    }
    /* per-app prefixes, Proton style */
    for (k = 0; k < p.env.n; k++) {
        char *eq = strchr(p.env.v[k], '=');
        if (eq && (!strncmp(p.env.v[k], "WINEPREFIX=", 11) ||
                   !strncmp(p.env.v[k], "STEAM_COMPAT_", 13) ||
                   !strncmp(p.env.v[k], "ANDROID_APP_DATA_DIR=", 21) ||
                   !strncmp(p.env.v[k], "DPREFIX=", 8))) {
            /* Darling creates its own prefix and rejects an existing one. */
            char *dir = xstrdup(eq + 1), *s;
            if (!strncmp(p.env.v[k], "DPREFIX=", 8)) {
                for (s = dir + strlen(dir); s > dir && *s != '/'; s--) {}
                *s = 0;
            }
            plat_mkdirs(dir);
            free(dir);
        }
    }
    return plat_spawn(p.argv.v, &p.env, NULL, 0, NULL);
}

static int cmd_doctor(cfg_t *c) {
    size_t i;
    printf("host    : %s %s\nconfig  : %s\ndata    : %s\n\n", gol_host_name(plat_host()),
           gol_arch_name(plat_arch()), plat_config_dir(), plat_data_dir());
    for (i = 0; i < c->n; i++) {
        const char *prog = c->v[i].key, *why = c->v[i].val;
        char *w;
        if (strcmp(c->v[i].sec, "doctor")) continue;
        w = plat_which(prog);
        if (!w) {
            /* installed through 'goliath backend install' or next to us */
            list_t names = {0};
            size_t k, s;
            static const char *const sub[] = {"", "/bin", "/files/bin", "/build"};
            be_names(c, &names);
            for (k = 0; k < names.n && !w; k++) {
                const char *root = be_get(c, names.v[k], "path");
                for (s = 0; root && s < 4 && !w; s++) {
                    char *f = fmt("%s%s/%s", root, sub[s], prog);
                    w = plat_which(f);
                    free(f);
                }
            }
            list_free(&names);
            if (!w) {
                char *d = plat_self_dir(), *f = fmt("%s/%s", d, prog);
                w = plat_which(f);
                free(f); free(d);
            }
        }
        printf("[%s] %-26s %s\n", w ? "ok" : "--", prog, w ? w : why);
        free(w);
    }
    return 0;
}

int main(int argc, char **argv) {
    cfg_t c;
    const char *cmd;
    int n = argc - 2;
    char **a = argv + 2;
    if (argc < 2) { usage(stderr); return 2; }
    cmd = argv[1];
    cfg_load(&c);
    if (!strcmp(cmd, "identify")) return cmd_identify(&c, n, a);
    if (!strcmp(cmd, "run")) return cmd_run(&c, n, a);
    if (!strcmp(cmd, "backend")) return cmd_backend(&c, n, a);
    if (!strcmp(cmd, "core")) return cmd_core(&c, n, a);
    if (!strcmp(cmd, "vm")) return cmd_vm(&c, n, a);
    if (!strcmp(cmd, "doctor")) return cmd_doctor(&c);
    if (!strcmp(cmd, "app")) return cmd_app(&c, n, a);
    if (!strcmp(cmd, "config")) { puts(cfg_path()); return 0; }
    if (!strcmp(cmd, "pin") || !strcmp(cmd, "unpin")) {
        int pin = cmd[0] == 'p';
        char *abs, *sec;
        if (n != 1 + pin) die("usage: goliath pin FILE NAME | unpin FILE");
        if (!(abs = plat_abspath(a[0]))) die("no such file: %s", a[0]);
        sec = fmt("app.%s", abs);
        if (pin) {
            if (!be_get(&c, a[1], "slot")) die("unknown backend: %s", a[1]);
            cfg_set(&c, sec, "backend", a[1]);
        } else cfg_del(&c, sec, NULL);
        cfg_save(&c);
        return 0;
    }
    if (!strcmp(cmd, "gui")) {
        char *d = plat_self_dir(), *g = fmt("%s/goliath_gui.py", d), *self = fmt("%s/goliath", d);
        char *py;
        list_t l = {0};
        if (!plat_exists(g)) { free(g); g = fmt("%s/../share/goliath/goliath_gui.py", d); }
        if (!plat_exists(g)) die("goliath_gui.py not found next to goliath or in share/goliath");
        py = plat_which("python3");
        if (!py) py = plat_which("python");
        if (!py) die("the GUI needs Python 3 with tkinter");
        plat_setenv("GOLIATH_BIN", self);
        list_add(&l, py); list_add(&l, g);
        return plat_spawn(l.v, NULL, NULL, 0, NULL);
    }
    if (!strcmp(cmd, "--version")) { puts("goliath " GOL_VERSION); return 0; }
    usage(!strcmp(cmd, "help") || !strcmp(cmd, "--help") ? stdout : stderr);
    return !strcmp(cmd, "help") || !strcmp(cmd, "--help") ? 0 : 2;
}
