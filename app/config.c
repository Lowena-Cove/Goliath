#include <ctype.h>
#include "app.h"
char *cfg_path(void) { return fmt("%s/goliath.ini", plat_config_dir()); }

static char *trim(char *s) {
    char *e;
    while (isspace((unsigned char)*s)) s++;
    e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}
static void push(cfg_t *c, const char *sec, const char *key, const char *val, int user) {
    if (c->n == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 256;
        c->v = realloc(c->v, c->cap * sizeof *c->v);
        if (!c->v) die("out of memory");
    }
    c->v[c->n].sec = xstrdup(sec);
    c->v[c->n].key = xstrdup(key);
    c->v[c->n].val = xstrdup(val);
    c->v[c->n].user = user;
    c->n++;
}
void cfg_add(cfg_t *c, const char *sec, const char *key, const char *val) {
    if (strpbrk(sec, "\r\n") || strpbrk(key, "\r\n=") || strpbrk(val, "\r\n"))
        die("config values may not contain line breaks");
    push(c, sec, key, val, 1);
}
const char *cfg_defaults_path(void) {
    static char *p;
    char *d;
    if (p) return p;
    if (getenv("GOLIATH_DEFAULTS")) return p = xstrdup(getenv("GOLIATH_DEFAULTS"));
    d = plat_self_dir();
    p = fmt("%s/defaults.ini", d);
    if (!plat_exists(p)) { free(p); p = fmt("%s/../share/goliath/defaults.ini", d); }
    free(d);
    if (!plat_exists(p)) die("defaults.ini not found (set GOLIATH_DEFAULTS)");
    return p;
}
/* Load one layer: parsed for the app, raw text kept for the freestanding core. */
static void load(cfg_t *c, const char *path, int user) {
    char sec[4096] = "", *text = NULL, *line, *next;
    size_t n = 0, cap = 0, got;
    FILE *f = fopen(path, "rb");
    if (!f) return;
    do {
        cap += 65536;
        if (!(text = realloc(text, cap))) die("out of memory");
        got = fread(text + n, 1, cap - n - 1, f);
        n += got;
    } while (got);
    fclose(f);
    text[n] = 0;
    {
        char *raw = xstrdup(text);
        gol_conf_add(&c->core, raw, strlen(raw));
    }
    for (line = text; line; line = next) {
        char *s, *eq;
        size_t l;
        if ((next = strchr(line, '\n'))) *next++ = 0;
        s = trim(line);
        l = strlen(s);
        if (!l || *s == '#' || *s == ';') continue;
        if (*s == '[' && s[l - 1] == ']') {
            s[l - 1] = 0;
            snprintf(sec, sizeof sec, "%s", s + 1);
        } else if ((eq = strchr(s, '='))) {
            *eq = 0;
            push(c, sec, trim(s), trim(eq + 1), user);
        }
    }
    free(text);
}
void cfg_load(cfg_t *c) {
    char *p = cfg_path(), *sys;
    const char *e = getenv("GOLIATH_SYSTEM_CONFIG");
    memset(c, 0, sizeof *c);
    sys = xstrdup(e ? e : "/etc/goliath/goliath.ini");
    load(c, cfg_defaults_path(), 0);
    load(c, sys, 0);
    load(c, p, 1);
    free(p); free(sys);
}
/* Grouped by section; written to a temp file then renamed. */
void cfg_save(const cfg_t *c) {
    char *p = cfg_path(), *tmp = fmt("%s.tmp", p);
    FILE *f;
    size_t i, j;
    if (plat_mkdirs(plat_config_dir())) die("cannot create %s", plat_config_dir());
    if (!(f = fopen(tmp, "w"))) die("cannot write %s", tmp);
    for (i = 0; i < c->n; i++) {
        if (!c->v[i].user) continue;
        for (j = 0; j < i; j++)
            if (c->v[j].user && !strcmp(c->v[j].sec, c->v[i].sec)) break;
        if (j < i) continue;
        fprintf(f, "[%s]\n", c->v[i].sec);
        for (j = i; j < c->n; j++)
            if (c->v[j].user && !strcmp(c->v[j].sec, c->v[i].sec))
                fprintf(f, "%s = %s\n", c->v[j].key, c->v[j].val);
        fputc('\n', f);
    }
    if (fclose(f)) die("cannot write %s", tmp);
    remove(p);
    if (rename(tmp, p)) die("cannot replace %s", p);
    free(tmp); free(p);
}
const char *cfg_get(const cfg_t *c, const char *sec, const char *key) {
    size_t i = c->n;
    while (i--)
        if (!strcmp(c->v[i].sec, sec) && !strcmp(c->v[i].key, key)) return c->v[i].val;
    return NULL;
}
void cfg_del(cfg_t *c, const char *sec, const char *key) {
    size_t i, n = 0;
    for (i = 0; i < c->n; i++) {
        kv_t *e = &c->v[i];
        if (e->user && !strcmp(e->sec, sec) && (!key || !strcmp(e->key, key))) {
            free(e->sec); free(e->key); free(e->val);
        } else c->v[n++] = *e;
    }
    c->n = n;
}
void cfg_set(cfg_t *c, const char *sec, const char *key, const char *val) {
    char *s = xstrdup(sec), *k = xstrdup(key), *v = xstrdup(val);
    cfg_del(c, s, k);
    cfg_add(c, s, k, v);
    free(s); free(k); free(v);
}
