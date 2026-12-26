#ifndef GOL_APP_H
#define GOL_APP_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "goliath/goliath.h"

/* growable NULL-terminated string list */
typedef struct { char **v; size_t n, cap; } list_t;
void list_add(list_t *l, const char *s);
void list_free(list_t *l);

void die(const char *fmt, ...);
char *xstrdup(const char *s);
char *fmt(const char *f, ...);                 /* malloc'd printf */
void json_str(FILE *f, const char *s);

/* platform */
gol_host plat_host(void);
gol_arch plat_arch(void);
const char *plat_config_dir(void);
const char *plat_data_dir(void);
int plat_exists(const char *p);
int plat_isdir(const char *p);
int plat_mkdirs(const char *p);
char *plat_abspath(const char *p);             /* NULL if it does not exist */
char *plat_which(const char *prog);            /* search PATH */
char *plat_self_dir(void);
void plat_setenv(const char *k, const char *v);
int plat_jobs(void);
void plat_remove_tree(const char *p);
int plat_pid_matches(long pid, const char *needle);
/* env is a list of "K=V" applied on top of the current environment. */
int plat_spawn(char **argv, const list_t *env, const char *cwd, int detach,
               const char *logfile);
int plat_shell(const char *line, const list_t *env, const char *cwd);
int plat_pid_alive(long pid);

/* config */
typedef struct { char *sec, *key, *val; int user; } kv_t;
typedef struct { kv_t *v; size_t n, cap; gol_conf core; } cfg_t;
const char *cfg_defaults_path(void);
char *cfg_path(void);
void cfg_load(cfg_t *c);
void cfg_save(const cfg_t *c);
const char *cfg_get(const cfg_t *c, const char *sec, const char *key);
void cfg_set(cfg_t *c, const char *sec, const char *key, const char *val);
void cfg_add(cfg_t *c, const char *sec, const char *key, const char *val);
void cfg_del(cfg_t *c, const char *sec, const char *key); /* key NULL: section */

/* backends */
const char *be_get(const cfg_t *c, const char *name, const char *key);
const char *be_default(const cfg_t *c, const char *slot);
void be_names(const cfg_t *c, list_t *out);
int be_preset(const cfg_t *c, const char *name);
void tokenize(const char *line, list_t *out);

/* launch */
typedef struct {
    gol_app app;
    gol_via via;
    char *backend;
    list_t argv, env;
} plan_t;
int identify_path(const cfg_t *c, const char *path, gol_app *out);
int plan_build(const cfg_t *c, const char *path, const char *backend,
               char **args, int nargs, plan_t *p, char **err);

int cmd_backend(cfg_t *c, int argc, char **argv);
int cmd_core(cfg_t *c, int argc, char **argv);
int cmd_vm(cfg_t *c, int argc, char **argv);
int vm_run(const cfg_t *c, const char *guest, const char *path, char **args, int nargs);
const char *core_for_system(const cfg_t *c, const char *sys);
const char *conf(const cfg_t *c, const char *sec, const char *key, const char *def);
int cmd_app(cfg_t *c, int argc, char **argv);
char *core_find(const cfg_t *c, const char *sys);
#endif
