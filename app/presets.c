#include "app.h"
/* Backends are [backend.NAME] sections; a section with `base = OTHER` inherits
 * every key it does not set itself. */
static const char *lookup(const cfg_t *c, const char *name, const char *key) {
    char *sec = fmt("backend.%s", name);
    const char *v = cfg_get(c, sec, key);
    free(sec);
    return v;
}
const char *be_get(const cfg_t *c, const char *name, const char *key) {
    const char *v = lookup(c, name, key), *base;
    int depth;
    for (depth = 0; !v && depth < 4; depth++) {
        if (!(base = lookup(c, name, "base"))) break;
        name = base;
        v = lookup(c, name, key);
    }
    return v;
}
const char *be_default(const cfg_t *c, const char *slot) {
    const char *v = cfg_get(c, "defaults", slot);
    return v ? v : "";
}
/* shipped by defaults.ini or the system config, i.e. not only the user's */
int be_preset(const cfg_t *c, const char *name) {
    size_t i;
    for (i = 0; i < c->n; i++)
        if (!c->v[i].user && !strncmp(c->v[i].sec, "backend.", 8) && !strcmp(c->v[i].sec + 8, name))
            return 1;
    return 0;
}
void be_names(const cfg_t *c, list_t *out) {
    size_t i, j;
    for (i = 0; i < c->n; i++) {
        if (strncmp(c->v[i].sec, "backend.", 8)) continue;
        for (j = 0; j < out->n; j++)
            if (!strcmp(out->v[j], c->v[i].sec + 8)) break;
        if (j == out->n) list_add(out, c->v[i].sec + 8);
    }
}
const char *conf(const cfg_t *c, const char *sec, const char *key, const char *def) {
    const char *v = cfg_get(c, sec, key);
    return v ? v : def;
}
