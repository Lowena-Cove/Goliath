#include <ctype.h>
#include <stdarg.h>
#include "app.h"

static const char *core_ext(void) {
    return plat_host() == GOL_HOST_WINDOWS ? "dll" :
           plat_host() == GOL_HOST_MACOS ? "dylib" : "so";
}
const char *core_for_system(const cfg_t *c, const char *sys) {
    return cfg_get(c, "cores", sys);
}
/* [cores] sys = name | /path; searches <data>/cores then [core-repo] dirs. */
char *core_find(const cfg_t *c, const char *sys) {
    const char *name = core_for_system(c, sys);
    list_t dirs = {0};
    char *p;
    size_t i;
    if (!name) return NULL;
    if (strchr(name, '/') || strchr(name, '\\'))
        return plat_exists(name) ? xstrdup(name) : NULL;
    p = fmt("%s/cores/%s_libretro.%s", plat_data_dir(), name, core_ext());
    if (plat_exists(p)) return p;
    free(p);
    tokenize(conf(c, "core-repo", "dirs", ""), &dirs);
    for (i = 0; i < dirs.n; i++) {
        p = fmt("%s/%s_libretro.%s", dirs.v[i], name, core_ext());
        if (plat_exists(p)) { list_free(&dirs); return p; }
        free(p);
    }
    list_free(&dirs);
    return NULL;
}

static int run_argv(const char *cwd, const char *a0, ...) {
    char *argv[16];
    int n = 0;
    va_list a;
    const char *s = a0;
    va_start(a, a0);
    while (s && n < 15) { argv[n++] = (char *)s; s = va_arg(a, const char *); }
    va_end(a);
    argv[n] = NULL;
    return plat_spawn(argv, NULL, cwd, 0, NULL);
}

static int ends(const char *s, const char *suf) {
    size_t a = strlen(s), b = strlen(suf);
    return a >= b && !strcmp(s + a - b, suf);
}
static int is_archive(const char *s) {
    return ends(s, ".tar.gz") || ends(s, ".tgz") || ends(s, ".tar.xz") ||
           ends(s, ".tar.zst") || ends(s, ".tar.bz2") || ends(s, ".tar") || ends(s, ".zip");
}
static int safe_name(const char *n) {
    const char *s;
    if (!*n || *n == '-' || *n == '.') return 0;
    for (s = n; *s; s++)
        if (!isalnum((unsigned char)*s) && !strchr("-_.", *s)) return 0;
    return 1;
}
/* Fetch a fork or alternative (git URL, archive URL or local directory) and
 * run the backend's build steps. */
static int backend_install(cfg_t *c, const char *name, int yes) {
    const char *src = be_get(c, name, "source"), *ref = be_get(c, name, "ref");
    char *sec = fmt("backend.%s", name), *base, *dir, *root, *jobs, *final;
    list_t steps = {0}, env = {0};
    size_t i;
    int rc;
    if (!src || !*src) die("backend '%s' has no source URL", name);
    if (strncmp(src, "https://", 8) && strncmp(src, "file://", 7) && !plat_isdir(src))
        die("source must be an https:// URL, file:// URL or local directory: %s", src);
    if (ref && *ref == '-') die("invalid ref: %s", ref);
    if (!is_archive(src)) {
        const char *from = name;
        int depth;
        for (depth = 0; from && depth < 4 && !steps.n; depth++) {
            char *s = fmt("backend.%s", from);
            for (i = 0; i < c->n; i++)
                if (!strcmp(c->v[i].sec, s) && !strcmp(c->v[i].key, "build"))
                    list_add(&steps, c->v[i].val);
            from = cfg_get(c, s, "base");
            free(s);
        }
    }

    printf("Backend : %s\nSource  : %s%s%s\n", name, src, ref ? " @ " : "", ref ? ref : "");
    for (i = 0; i < steps.n; i++) printf("Build   : %s\n", steps.v[i]);
    if (!yes) {
        char a[8];
        printf("This downloads and may execute code from that source. Continue? [y/N] ");
        fflush(stdout);
        if (!fgets(a, sizeof a, stdin) || (a[0] != 'y' && a[0] != 'Y')) return 1;
    }
    base = fmt("%s/backends/%s", plat_data_dir(), name);
    dir = fmt("%s/src", base);
    root = fmt("%s/root", base);
    plat_remove_tree(dir);
    plat_remove_tree(root);
    if (plat_mkdirs(base)) die("cannot create %s", base);

    if (plat_isdir(src)) {
        final = plat_abspath(src);
    } else if (is_archive(src)) {
        char *file = fmt("%s/download", base);
        if (run_argv(NULL, "curl", "-fL", "--retry", "3", "-o", file, "--", src, NULL))
            die("download failed");
        plat_mkdirs(dir);
        if (ends(src, ".zip") && plat_host() != GOL_HOST_WINDOWS)
            rc = run_argv(NULL, "unzip", "-q", file, "-d", dir, NULL);
        else rc = run_argv(NULL, "tar", "-xf", file, "-C", dir, NULL);
        if (rc) die("extraction failed");
        remove(file);
        free(file);
        final = xstrdup(dir);
    } else {
        rc = ref ? run_argv(NULL, "git", "clone", "--depth", "1", "--recurse-submodules",
                            "--shallow-submodules", "--branch", ref, "--", src, dir, NULL)
                 : run_argv(NULL, "git", "clone", "--depth", "1", "--recurse-submodules",
                            "--shallow-submodules", "--", src, dir, NULL);
        if (rc) die("git clone failed");
        final = xstrdup(dir);
    }
    if (steps.n) {
        plat_mkdirs(root);
        jobs = fmt("GOL_JOBS=%d", plat_jobs());
        list_add(&env, jobs);
        list_add(&env, fmt("GOL_ROOT=%s", root));
        list_add(&env, fmt("GOL_SRC=%s", final));
        for (i = 0; i < steps.n; i++)
            if (plat_shell(steps.v[i], &env, final)) die("build step failed: %s", steps.v[i]);
        free(final);
        final = xstrdup(root);
    } else if (!plat_isdir(src)) {
        /* Release archives usually wrap everything in one directory. */
        char *probe = fmt("%s/proton", final);
        if (!plat_exists(probe) && plat_host() != GOL_HOST_WINDOWS) {
            char *flat = fmt("set -- ./*; if [ $# -eq 1 ] && [ -d \"$1\" ]; then "
                             "mv \"$1\" ../only && cd .. && rmdir src && mv only src; fi");
            plat_shell(flat, NULL, final);
            free(flat);
        }
        free(probe);
    }
    cfg_set(c, sec, "path", final);
    cfg_save(c);
    printf("Installed '%s' at %s\n", name, final);
    if (!steps.n && !plat_isdir(src))
        printf("No build steps configured. If this is source code, add them with:\n"
               "  goliath backend set %s build+='<command>'\n", name);
    list_free(&steps); list_free(&env);
    free(sec); free(base); free(dir); free(root); free(final);
    return 0;
}

static void print_json_field(const char *k, const char *v, int comma) {
    json_str(stdout, k);
    fputc(':', stdout);
    json_str(stdout, v ? v : "");
    if (comma) fputc(',', stdout);
}

int cmd_backend(cfg_t *c, int argc, char **argv) {
    const char *op = argc ? argv[0] : "list";
    if (!strcmp(op, "list")) {
        list_t names = {0};
        size_t i;
        int json = argc > 1 && !strcmp(argv[1], "--json");
        be_names(c, &names);
        if (json) putchar('[');
        for (i = 0; i < names.n; i++) {
            const char *n = names.v[i], *slot = be_get(c, n, "slot");
            int def = slot && !strcmp(be_default(c, slot), n);
            if (json) {
                if (i) putchar(',');
                putchar('{');
                print_json_field("name", n, 1);
                print_json_field("slot", slot, 1);
                print_json_field("source", be_get(c, n, "source"), 1);
                print_json_field("ref", be_get(c, n, "ref"), 1);
                print_json_field("command", be_get(c, n, "command"), 1);
                print_json_field("env", be_get(c, n, "env"), 1);
                print_json_field("path", be_get(c, n, "path"), 1);
                print_json_field("desc", be_get(c, n, "desc"), 1);
                printf("\"default\":%s,\"preset\":%s}", def ? "true" : "false",
                       be_preset(c, n) ? "true" : "false");
            } else
                printf("%c %-14s %-8s %s\n", def ? '*' : ' ', n, slot ? slot : "?",
                       be_get(c, n, "source") ? be_get(c, n, "source") : "");
        }
        if (json) puts("]");
        list_free(&names);
        return 0;
    }
    if (argc < 2) die("usage: goliath backend %s NAME ...", op);
    if (!strcmp(op, "show")) {
        static const char *const keys[] = {"slot", "base", "desc", "source", "ref", "path",
            "command", "command.msi", "command.batch", "command.app", "command.dmg",
            "command.pkg", "env"};
        size_t i;
        char *sec = fmt("backend.%s", argv[1]);
        if (!be_get(c, argv[1], "slot")) die("unknown backend: %s", argv[1]);
        for (i = 0; i < sizeof keys / sizeof keys[0]; i++) {
            const char *v = be_get(c, argv[1], keys[i]);
            if (v && *v) printf("%s = %s\n", keys[i], v);
        }
        for (i = 0; i < c->n; i++)
            if (!strcmp(c->v[i].sec, sec) && !strcmp(c->v[i].key, "build"))
                printf("build = %s\n", c->v[i].val);
        free(sec);
        return 0;
    }
    if (!strcmp(op, "use")) {
        const char *slot;
        if (argc < 3) die("usage: goliath backend use SLOT NAME");
        slot = be_get(c, argv[2], "slot");
        /* "linux.foreign" is a second default within the linux slot */
        if (!slot || strncmp(slot, argv[1], strlen(slot)) ||
            (argv[1][strlen(slot)] && argv[1][strlen(slot)] != '.'))
            die("'%s' is not a %s backend", argv[2], argv[1]);
        cfg_set(c, "defaults", argv[1], argv[2]);
        cfg_save(c);
        return 0;
    }
    if (!strcmp(op, "add")) {
        /* add NAME SLOT URL [BASE] : a fork inherits BASE's launch settings */
        const char *base = NULL;
        char *sec;
        if (argc < 4) die("usage: goliath backend add NAME SLOT URL [BASE]");
        if (!safe_name(argv[1])) die("name may only contain letters, digits, - _ .");
        if (!*be_default(c, argv[2])) die("unknown slot: %s", argv[2]);
        if (be_preset(c, argv[1])) die("'%s' is a shipped backend; use 'backend set'", argv[1]);
        sec = fmt("backend.%s", argv[1]);
        base = argc > 4 ? argv[4] : cfg_get(c, sec, "base");
        if (!base) base = be_default(c, argv[2]);
        free(sec);
        if (!strcmp(base, argv[1])) {
            /* this fork is the current default: fall back to the shipped one */
            base = NULL;
            for (size_t i = 0; i < c->n && !base; i++)
                if (!c->v[i].user && !strcmp(c->v[i].sec, "defaults") && !strcmp(c->v[i].key, argv[2]))
                    base = c->v[i].val;
            if (!base) die("name a base backend");
        }
        if (!be_get(c, base, "slot") || strcmp(be_get(c, base, "slot"), argv[2]))
            die("base '%s' is not a %s backend", base, argv[2]);
        sec = fmt("backend.%s", argv[1]);
        base = xstrdup(base); /* cfg_set frees the value it replaces */
        cfg_set(c, sec, "slot", argv[2]);
        cfg_set(c, sec, "base", base);
        cfg_set(c, sec, "source", argv[3]);
        cfg_save(c);
        printf("Added '%s' (%s, based on %s).\n", argv[1], argv[2], base);
        free(sec);
        return 0;
    }
    if (!strcmp(op, "set")) {
        char *sec = fmt("backend.%s", argv[1]);
        int i;
        if (!be_get(c, argv[1], "slot")) die("unknown backend: %s", argv[1]);
        for (i = 2; i < argc; i++) {
            char *k = xstrdup(argv[i]), *eq = strchr(k, '=');
            size_t n;
            if (!eq) die("expected key=value: %s", argv[i]);
            *eq = 0;
            n = strlen(k);
            if (n && k[n - 1] == '+') { k[n - 1] = 0; cfg_add(c, sec, k, eq + 1); }
            else if (!eq[1]) cfg_del(c, sec, k);
            else cfg_set(c, sec, k, eq + 1);
            free(k);
        }
        cfg_save(c);
        free(sec);
        return 0;
    }
    if (!strcmp(op, "install")) {
        if (!safe_name(argv[1]) || !be_get(c, argv[1], "slot")) die("unknown backend: %s", argv[1]);
        return backend_install(c, argv[1], argc > 2 && !strcmp(argv[2], "--yes"));
    }
    if (!strcmp(op, "remove")) {
        char *sec = fmt("backend.%s", argv[1]), *base;
        size_t i = 0;
        if (!safe_name(argv[1]) || !be_get(c, argv[1], "slot")) die("unknown backend: %s", argv[1]);
        base = fmt("%s/backends/%s", plat_data_dir(), argv[1]);
        plat_remove_tree(base);
        cfg_del(c, sec, NULL);
        while (i < c->n)
            if (c->v[i].user && !strcmp(c->v[i].sec, "defaults") && !strcmp(c->v[i].val, argv[1]))
            {
                char *key = xstrdup(c->v[i].key); /* cfg_del frees the entry */
                cfg_del(c, "defaults", key);
                free(key);
            }
            else i++;
        cfg_save(c);
        free(sec); free(base);
        return 0;
    }
    die("unknown backend command: %s", op);
    return 2;
}

static char *subst(char *s, const char *what, const char *with) {
    char *p = strstr(s, what), *r;
    if (!p) return s;
    r = fmt("%.*s%s%s", (int)(p - s), s, with, p + strlen(what));
    free(s);
    return r;
}
static int core_install(cfg_t *c, const char *sys) {
    const char *name = core_for_system(c, sys), *host = gol_host_name(plat_host()), *os, *arch;
    char *k, *dir, *zip, *url;
    int rc;
    if (!name || !safe_name(name)) die("no downloadable core for '%s'", sys);
    k = fmt("os.%s", host);
    os = cfg_get(c, "core-repo", k);
    free(k);
    k = fmt("arch.%s.%s", host, gol_arch_name(plat_arch()));
    arch = cfg_get(c, "core-repo", k);
    free(k);
    if (!os || !arch || !cfg_get(c, "core-repo", "url"))
        die("no core repository configured for this host ([core-repo])");
    url = xstrdup(cfg_get(c, "core-repo", "url"));
    url = subst(url, "{os}", os);
    url = subst(url, "{arch}", arch);
    url = subst(url, "{core}", name);
    url = subst(url, "{ext}", core_ext());
    if (strncmp(url, "https://", 8) && strncmp(url, "file://", 7))
        die("core repository must be an https:// or file:// URL");
    dir = fmt("%s/cores", plat_data_dir());
    zip = fmt("%s/%s.zip", dir, name);
    if (plat_mkdirs(dir)) die("cannot create %s", dir);
    if (run_argv(NULL, "curl", "-fL", "--retry", "3", "-o", zip, "--", url, NULL))
        die("download failed: %s", url);
    rc = plat_host() == GOL_HOST_WINDOWS ?
         run_argv(NULL, "tar", "-xf", zip, "-C", dir, NULL) :
         run_argv(NULL, "unzip", "-oq", zip, "-d", dir, NULL);
    remove(zip);
    free(dir); free(zip); free(url);
    if (rc) die("extraction failed");
    printf("Installed core %s\n", name);
    return 0;
}

int cmd_core(cfg_t *c, int argc, char **argv) {
    const char *op = argc ? argv[0] : "list";
    size_t i;
    if (!strcmp(op, "list")) {
        list_t seen = {0};
        for (i = 0; i < c->n; i++) {
            size_t j;
            char *p;
            if (strcmp(c->v[i].sec, "cores")) continue;
            for (j = 0; j < seen.n && strcmp(seen.v[j], c->v[i].key); j++) {}
            if (j < seen.n) continue;
            list_add(&seen, c->v[i].key);
            p = core_find(c, c->v[i].key);
            printf("%-13s %-20s %s\n", c->v[i].key, core_for_system(c, c->v[i].key),
                   p ? p : "(not installed)");
            free(p);
        }
        list_free(&seen);
        return 0;
    }
    if (!strcmp(op, "set") && argc == 3) {
        cfg_set(c, "cores", argv[1], argv[2]);
        cfg_save(c);
        return 0;
    }
    if (!strcmp(op, "install") && argc == 2) return core_install(c, argv[1]);
    die("usage: goliath core list | install SYSTEM | set SYSTEM NAME|PATH");
    return 2;
}
