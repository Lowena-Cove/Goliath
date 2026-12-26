#include <stdarg.h>
#include "app.h"
void die(const char *f, ...) {
    va_list a;
    va_start(a, f);
    fputs("goliath: ", stderr);
    vfprintf(stderr, f, a);
    fputc('\n', stderr);
    va_end(a);
    exit(2);
}
char *xstrdup(const char *s) {
    char *d = malloc(strlen(s) + 1);
    if (!d) die("out of memory");
    return strcpy(d, s);
}
char *fmt(const char *f, ...) {
    va_list a;
    int n;
    char *s;
    va_start(a, f); n = vsnprintf(NULL, 0, f, a); va_end(a);
    s = malloc((size_t)n + 1);
    if (!s) die("out of memory");
    va_start(a, f); vsnprintf(s, (size_t)n + 1, f, a); va_end(a);
    return s;
}
void list_add(list_t *l, const char *s) {
    if (l->n + 2 > l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->v = realloc(l->v, l->cap * sizeof *l->v);
        if (!l->v) die("out of memory");
    }
    l->v[l->n++] = xstrdup(s);
    l->v[l->n] = NULL;
}
void list_free(list_t *l) {
    size_t i;
    for (i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    memset(l, 0, sizeof *l);
}
void json_str(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') fprintf(f, "\\%c", ch);
        else if (ch < 32) fprintf(f, "\\u%04x", ch);
        else fputc(ch, f);
    }
    fputc('"', f);
}
/* Split a command template into arguments. Double and single quotes group. */
void tokenize(const char *s, list_t *out) {
    char *buf = malloc(strlen(s) + 1);
    if (!buf) die("out of memory");
    while (*s) {
        size_t n = 0;
        char q = 0;
        while (*s == ' ' || *s == '\t') s++;
        if (!*s) break;
        for (; *s && (q || (*s != ' ' && *s != '\t')); s++) {
            if (q && *s == q) q = 0;
            else if (!q && (*s == '"' || *s == '\'')) q = *s;
            else buf[n++] = *s;
        }
        buf[n] = 0;
        list_add(out, buf);
    }
    free(buf);
}
