/* Make foreign apps behave like installed native ones: menu entries that
 * launch with a double click, and file-type association. */
#include <ctype.h>
#include <sys/stat.h>
#include "app.h"

static const char *home(void) {
    const char *h = getenv(plat_host() == GOL_HOST_WINDOWS ? "USERPROFILE" : "HOME");
    return h ? h : ".";
}
/* directory that holds launcher entries; [integration] apps-dir overrides */
static char *apps_dir(const cfg_t *c) {
    const char *v = cfg_get(c, "integration", "apps-dir"), *x;
    if (v) return xstrdup(v);
    if (plat_host() == GOL_HOST_MACOS) return fmt("%s/Applications", home());
    if (plat_host() == GOL_HOST_WINDOWS) {
        x = getenv("APPDATA");
        return fmt("%s/Microsoft/Windows/Start Menu/Programs/Goliath", x ? x : home());
    }
    x = getenv("XDG_DATA_HOME");
    return x && *x ? fmt("%s/applications", x) : fmt("%s/.local/share/applications", home());
}
static char *slug(const char *name) {
    char *s = xstrdup(name), *p, *u;
    unsigned h = 2166136261u;
    const char *q;
    for (q = name; *q; q++) h = (h ^ (unsigned char)*q) * 16777619u;
    for (p = s; *p; p++)
        if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_') *p = '_';
    u = fmt("%s-%08x", s, h);
    free(s);
    return u;
}
static char *entry_path(const cfg_t *c, const char *name) {
    char *d = apps_dir(c), *s = slug(name), *p;
    if (plat_host() == GOL_HOST_MACOS) p = fmt("%s/%s.app", d, s);
    else if (plat_host() == GOL_HOST_WINDOWS) p = fmt("%s/%s.cmd", d, s);
    else p = fmt("%s/goliath-%s.desktop", d, s);
    free(d); free(s);
    return p;
}
static char *self_path(void) {
    char *d = plat_self_dir(), *p = fmt("%s/goliath", d);
    free(d);
    return p;
}
static void write_exec(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f)) die("cannot write %s", path);
#ifndef _WIN32
    chmod(path, 0755);
#endif
}
/* Desktop Entry Specification quoting for one Exec argument. */
static char *desktop_quote(const char *s) {
    char *o = malloc(strlen(s) * 5 + 3), *p = o;
    if (!o) die("out of memory");
    *p++ = '"';
    for (; *s; s++) {
        if (*s == '"' || *s == '`' || *s == '$') { *p++ = '\\'; *p++ = '\\'; }
        if (*s == '\\') { memcpy(p, "\\\\\\", 3); p += 3; }
        if (*s == '%') *p++ = '%';
        *p++ = *s;
    }
    *p++ = '"'; *p = 0;
    return o;
}
static char *sh_quote(const char *s) {
    char *o = malloc(strlen(s) * 4 + 3), *p = o;
    if (!o) die("out of memory");
    *p++ = '\'';
    for (; *s; s++) {
        if (*s == '\'') { memcpy(p, "'\\''", 4); p += 4; }
        else *p++ = *s;
    }
    *p++ = '\''; *p = 0;
    return o;
}

static int app_add(cfg_t *c, const char *file, const char *name) {
    char *abs = plat_abspath(file), *self = self_path(), *dir = apps_dir(c), *path, *text, *sec;
    const char *base, *s;
    gol_app a;
    char *cwd;
    size_t i;
    if (!abs) die("no such file: %s", file);
    if (identify_path(c, abs, &a)) die("unrecognised file type: %s", file);
    for (base = s = abs; *s; s++) if ((*s == '/' || *s == '\\') && s[1]) base = s + 1;
    if (!name) name = base;
    if (strpbrk(name, "\r\n") || strpbrk(abs, "\r\n")) die("names may not contain line breaks");
    if (plat_mkdirs(dir)) die("cannot create %s", dir);
    path = entry_path(c, name);
    cwd = xstrdup(abs);
    for (i = strlen(cwd); i > 1 && cwd[i - 1] != '/' && cwd[i - 1] != '\\'; i--) {}
    cwd[i > 1 ? i - 1 : 1] = 0;
    if (plat_host() == GOL_HOST_MACOS) {
        char *m = fmt("%s/Contents/MacOS", path), *run = fmt("%s/run", m),
             *plist = fmt("%s/Contents/Info.plist", path), *q = sh_quote(abs), *g = sh_quote(self);
        if (plat_mkdirs(m)) die("cannot create %s", m);
        char *d = sh_quote(cwd);
        text = fmt("#!/bin/sh\ncd %s && exec %s run %s\n", d, g, q);
        free(d);
        write_exec(run, text);
        write_exec(plist, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
                   "<key>CFBundleExecutable</key><string>run</string></dict></plist>\n");
        free(m); free(run); free(plist); free(q); free(g);
    } else if (plat_host() == GOL_HOST_WINDOWS) {
        if (strpbrk(abs, "%\"")) die("this file name cannot be used in a launcher");
        text = fmt("@echo off\r\ncd /d \"%s\"\r\n\"%s\" run \"%s\" %%*\r\n", cwd, self, abs);
        write_exec(path, text);
    } else {
        char *g = desktop_quote(self), *q = desktop_quote(abs);
        text = fmt("[Desktop Entry]\nType=Application\nName=%s\nExec=%s run %s\n"
                   "Path=%s\nTerminal=false\nCategories=%s;\nX-Goliath-Kind=%s\n",
                   name, g, q, cwd, a.kind == GOL_APP_ROM ? "Game;Emulator" : "Utility",
                   gol_kind_name(a.kind));
        write_exec(path, text);
        free(g); free(q);
    }
    sec = fmt("installed.%s", name);
    cfg_set(c, sec, "file", abs);
    cfg_save(c);
    printf("Added '%s' -> %s\n", name, path);
    free(abs); free(self); free(dir); free(path); free(text); free(sec); free(cwd);
    return 0;
}

static int app_remove(cfg_t *c, const char *name) {
    char *sec = fmt("installed.%s", name), *path;
    if (!cfg_get(c, sec, "file")) die("no such app: %s", name);
    path = entry_path(c, name);
    if (plat_host() == GOL_HOST_MACOS) {
        static const char *const inner[] = {"/Contents/MacOS/run", "/Contents/Info.plist",
                                            "/Contents/MacOS", "/Contents", ""};
        int i;
        for (i = 0; i < 5; i++) {
            char *p = fmt("%s%s", path, inner[i]);
            remove(p);
            free(p);
        }
    } else remove(path);
    cfg_del(c, sec, NULL);
    cfg_save(c);
    free(sec); free(path);
    return 0;
}

/* Register Goliath as the opener for foreign file types (XDG desktops). The
 * list of MIME types is [integration] mime in the configuration. */
static int app_associate(cfg_t *c) {
    const char *mime = cfg_get(c, "integration", "mime");
    char *dir = apps_dir(c), *self = self_path(), *g = desktop_quote(self), *path, *text;
    list_t types = {0};
    size_t i;
    if (plat_host() != GOL_HOST_LINUX && plat_host() != GOL_HOST_BSD)
        die("file association is automatic only on XDG desktops; use 'goliath app add'");
    if (!mime) die("[integration] mime is not configured");
    if (plat_mkdirs(dir)) die("cannot create %s", dir);
    path = fmt("%s/goliath.desktop", dir);
    text = fmt("[Desktop Entry]\nType=Application\nName=Goliath\nExec=%s run %%f\n"
               "NoDisplay=true\nMimeType=%s\n", g, mime);
    write_exec(path, text);
    printf("Wrote %s\n", path);
    if (plat_which("xdg-mime")) {
        char *m = xstrdup(mime), *t;
        for (t = strtok(m, ";"); t; t = strtok(NULL, ";")) list_add(&types, t);
        for (i = 0; i < types.n; i++) {
            char *argv[] = {"xdg-mime", "default", "goliath.desktop", types.v[i], NULL};
            plat_spawn(argv, NULL, NULL, 0, NULL);
        }
        free(m);
        list_free(&types);
    }
    free(dir); free(self); free(g); free(path); free(text);
    return 0;
}

int cmd_app(cfg_t *c, int argc, char **argv) {
    const char *op = argc ? argv[0] : "list";
    size_t i;
    if (!strcmp(op, "add") && (argc == 2 || argc == 3))
        return app_add(c, argv[1], argc == 3 ? argv[2] : NULL);
    if (!strcmp(op, "remove") && argc == 2) return app_remove(c, argv[1]);
    if (!strcmp(op, "associate")) return app_associate(c);
    if (!strcmp(op, "list")) {
        for (i = 0; i < c->n; i++)
            if (!strncmp(c->v[i].sec, "installed.", 10) && !strcmp(c->v[i].key, "file"))
                printf("%-30s %s\n", c->v[i].sec + 10, c->v[i].val);
        return 0;
    }
    die("usage: goliath app add FILE [NAME] | list | remove NAME | associate");
    return 2;
}
