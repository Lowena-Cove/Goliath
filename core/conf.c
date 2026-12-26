#include "goliath/goliath.h"

int gol_conf_add(gol_conf *c, const char *text, size_t len) {
    if (c->n >= GOL_CONF_LAYERS) return -1;
    c->text[c->n] = text;
    c->len[c->n] = len;
    c->n++;
    return 0;
}

static int space(char c) { return c == ' ' || c == '\t' || c == '\r'; }
/* does [p, p+n) equal the NUL-terminated s? */
static int same(const char *p, size_t n, const char *s) {
    size_t i;
    for (i = 0; i < n; i++) if (!s[i] || s[i] != p[i]) return 0;
    return !s[n];
}

int gol_conf_get(const gol_conf *c, const char *section, const char *key,
                 char *out, size_t cap) {
    int layer, found = 0;
    if (!c || !cap) return 0;
    for (layer = 0; layer < c->n; layer++) {
        const char *t = c->text[layer];
        size_t n = c->len[layer], i = 0;
        int in = 0;
        while (i < n) {
            size_t a = i, b, eq;
            while (i < n && t[i] != '\n') i++;
            b = i++;
            while (a < b && space(t[a])) a++;
            while (b > a && space(t[b - 1])) b--;
            if (a == b || t[a] == '#' || t[a] == ';') continue;
            if (t[a] == '[' && t[b - 1] == ']') {
                in = same(t + a + 1, b - a - 2, section);
                continue;
            }
            if (!in) continue;
            for (eq = a; eq < b && t[eq] != '='; eq++) {}
            if (eq == b) continue;
            {
                size_t ke = eq, v = eq + 1, j;
                while (ke > a && space(t[ke - 1])) ke--;
                if (!same(t + a, ke - a, key)) continue;
                while (v < b && space(t[v])) v++;
                for (j = 0; v + j < b && j + 1 < cap; j++) out[j] = t[v + j];
                out[j] = 0;
                found = 1;
            }
        }
    }
    return found;
}
