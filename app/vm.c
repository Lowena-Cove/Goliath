/* Guest VM backend for apps no translation layer covers (BSD everywhere,
 * Linux on macOS). QEMU + cloud-init image + ssh. */
#include "app.h"
#ifdef _WIN32
#include <windows.h>
#define NAP() Sleep(3000)
#else
#include <unistd.h>
#define NAP() sleep(3)
#endif

typedef struct {
    const char *name, *image, *port, *mem, *cpus, *timeout, *qemu, *size, *user, *groups, *sudo, *poweroff;
    char *dir, *disk, *base, *key, *seed, *pid, *log, *hosts;
} vm_t;

static const char *opt(const cfg_t *c, const char *name, const char *key) {
    char *sec = fmt("vm.%s", name);
    const char *v = cfg_get(c, sec, key);
    if (!v) die("[%s] is missing '%s' in the configuration", sec, key);
    free(sec);
    return v;
}
static void vm_init(const cfg_t *c, const char *name, vm_t *m) {
    const char *s;
    for (s = name; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_'))
            die("invalid guest name: %s", name);
    m->name = name;
    m->image = opt(c, name, "image");
    m->port = opt(c, name, "port");
    m->mem = opt(c, name, "memory");
    m->cpus = opt(c, name, "cpus");
    m->timeout = opt(c, name, "timeout");
    m->qemu = opt(c, name, "qemu");
    m->size = opt(c, name, "disk");
    m->user = opt(c, name, "user");
    m->groups = opt(c, name, "groups");
    m->sudo = opt(c, name, "sudo");
    m->poweroff = opt(c, name, "poweroff");
    m->dir = fmt("%s/vm/%s", plat_data_dir(), m->name);
    m->disk = fmt("%s/disk.qcow2", m->dir);
    m->base = fmt("%s/base.img", m->dir);
    m->key = fmt("%s/id_ed25519", m->dir);
    m->seed = fmt("%s/seed.iso", m->dir);
    m->pid = fmt("%s/qemu.pid", m->dir);
    m->log = fmt("%s/console.log", m->dir);
    m->hosts = fmt("%s/known_hosts", m->dir);
}
static int running(const vm_t *m) {
    FILE *f = fopen(m->pid, "r");
    long p = 0;
    if (!f) return 0;
    if (fscanf(f, "%ld", &p) != 1) p = 0;
    fclose(f);
    return plat_pid_matches(p, m->disk);
}
static int sp(list_t *a, const char *logfile, int detach) {
    int rc = plat_spawn(a->v, NULL, NULL, detach, logfile);
    list_free(a);
    return rc;
}
static void addv(list_t *l, const char *const *v) { while (*v) list_add(l, *v++); }

static void write_file(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f)) die("cannot write %s", path);
}

static void vm_setup(const vm_t *m) {
    list_t a = {0};
    char *seeddir = fmt("%s/seed", m->dir), *ud = fmt("%s/user-data", seeddir),
         *md = fmt("%s/meta-data", seeddir), *pub = fmt("%s.pub", m->key), *text, *tool;
    char pk[1024];
    FILE *f;
    int xz = strlen(m->image) > 3 && !strcmp(m->image + strlen(m->image) - 3, ".xz");
    if (running(m)) die("stop the VM first: goliath vm stop %s", m->name);
    if (plat_mkdirs(seeddir)) die("cannot create %s", seeddir);
    if (!plat_exists(m->base)) {
        char *part = fmt("%s/image.part%s", m->dir, xz ? ".xz" : "");
        const char *dl[] = {"curl", "-fL", "--retry", "3", "-o", part, "--", m->image, NULL};
        addv(&a, dl);
        if (sp(&a, NULL, 0)) die("image download failed: %s", m->image);
        if (xz) {
            const char *un[] = {"xz", "-df", part, NULL};
            addv(&a, un);
            if (sp(&a, NULL, 0)) die("decompression failed");
            part[strlen(part) - 3] = 0;
        }
        if (rename(part, m->base)) die("cannot store image");
        free(part);
    }
    remove(m->disk); remove(m->key); remove(pub); remove(m->hosts); remove(m->seed);
    {
        const char *img[] = {"qemu-img", "create", "-q", "-f", "qcow2", "-F", "qcow2",
                             "-b", m->base, m->disk, m->size, NULL};
        const char *kg[] = {"ssh-keygen", "-q", "-t", "ed25519", "-N", "", "-f", m->key, NULL};
        addv(&a, img);
        if (sp(&a, NULL, 0)) die("qemu-img failed (is QEMU installed?)");
        addv(&a, kg);
        if (sp(&a, NULL, 0)) die("ssh-keygen failed");
    }
    if (!(f = fopen(pub, "r")) || !fgets(pk, sizeof pk, f)) die("cannot read %s", pub);
    fclose(f);
    pk[strcspn(pk, "\r\n")] = 0;
    text = fmt("#cloud-config\nusers:\n  - name: %s\n    shell: /bin/sh\n"
               "%s%s%s%s%s%s"
               "    ssh_authorized_keys:\n      - %s\n", m->user,
               *m->groups ? "    groups: " : "", m->groups, *m->groups ? "\n" : "",
               *m->sudo ? "    sudo: " : "", m->sudo, *m->sudo ? "\n" : "", pk);
    write_file(ud, text);
    free(text);
    text = fmt("instance-id: goliath-%s\nlocal-hostname: goliath-%s\n", m->name, m->name);
    write_file(md, text);
    free(text);
    if ((tool = plat_which("xorriso"))) {
        const char *x[] = {tool, "-as", "mkisofs", "-quiet", "-o", m->seed, "-V", "cidata",
                           "-J", "-r", ud, md, NULL};
        addv(&a, x);
    } else if ((tool = plat_which("genisoimage")) || (tool = plat_which("mkisofs"))) {
        const char *x[] = {tool, "-quiet", "-o", m->seed, "-V", "cidata", "-J", "-r", ud, md, NULL};
        addv(&a, x);
    } else if ((tool = plat_which("hdiutil"))) {
        const char *x[] = {tool, "makehybrid", "-quiet", "-iso", "-joliet",
                           "-default-volume-name", "cidata", "-o", m->seed, seeddir, NULL};
        addv(&a, x);
    } else die("need xorriso, genisoimage or hdiutil to build the cloud-init seed");
    if (sp(&a, NULL, 0)) die("could not build cloud-init seed");
    free(tool); free(seeddir); free(ud); free(md); free(pub);
    printf("VM '%s' prepared in %s\n", m->name, m->dir);
}

static void ssh_opts(const vm_t *m, list_t *a, const char *portflag) {
    char *kh = fmt("UserKnownHostsFile=%s", m->hosts);
    const char *v[] = {"-i", m->key, portflag, m->port, "-o", kh, "-o",
                       "StrictHostKeyChecking=accept-new", "-o", "ConnectTimeout=10",
                       "-o", "BatchMode=yes", "-o", "IdentitiesOnly=yes",
                       "-o", "LogLevel=ERROR", NULL};
    addv(a, v);
    free(kh);
}
static int ssh_run(const vm_t *m, const char *cmd, const char *log) {
    list_t a = {0};
    char *target;
    list_add(&a, "ssh");
    ssh_opts(m, &a, "-p");
    target = fmt("%s@127.0.0.1", m->user);
    list_add(&a, target);
    free(target);
    list_add(&a, cmd);
    return sp(&a, log, 0);
}
static void vm_start(const vm_t *m) {
    list_t a = {0};
    char *drive, *seed, *nic, *serial;
    long left = atol(m->timeout);
    char *ql;
    if (!plat_exists(m->disk) || !plat_exists(m->seed)) vm_setup(m);
    if (!running(m)) {
        char *q = plat_which(m->qemu);
        if (!q) die("%s is not installed", m->qemu);
        free(q);
        remove(m->pid);
        const char *accel = plat_host() == GOL_HOST_LINUX ? "kvm" :
                            plat_host() == GOL_HOST_MACOS ? "hvf" :
                            plat_host() == GOL_HOST_WINDOWS ? "whpx" : "tcg";
        drive = fmt("file=%s,if=virtio,format=qcow2", m->disk);
        seed = fmt("file=%s,if=virtio,format=raw,readonly=on", m->seed);
        nic = fmt("user,model=virtio-net-pci,hostfwd=tcp:127.0.0.1:%s-:22", m->port);
        serial = fmt("file:%s", m->log);
        ql = fmt("%s/qemu.log", m->dir);
        {
            const char *q[] = {m->qemu, "-accel", accel, "-accel", "tcg",
                "-m", m->mem, "-smp", m->cpus, "-drive", drive, "-drive", seed,
                "-nic", nic, "-display", "none", "-serial", serial, "-monitor", "none",
                "-pidfile", m->pid, NULL};
            addv(&a, q);
        }
        if (sp(&a, ql, 1)) die("cannot start %s", m->qemu);
        free(drive); free(seed); free(nic); free(serial); free(ql);
    }
    fprintf(stderr, "goliath: waiting for %s guest (console: %s)\n", m->name, m->log);
    ql = fmt("%s/ssh.log", m->dir);
    for (; left > 0; left -= 3) {
        if (!ssh_run(m, "true", ql)) { free(ql); return; }
        NAP();
        if (left < atol(m->timeout) - 6 && !running(m))
            die("QEMU exited; see %s/qemu.log", m->dir);
    }
    die("guest did not accept ssh in %s s; see %s", m->timeout, m->log);
}

/* POSIX single-quoting for the guest shell. */
static char *shq(const char *s) {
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

int vm_run(const cfg_t *c, const char *guest, const char *path, char **args, int nargs) {
    vm_t m;
    list_t a = {0};
    char *abs = plat_abspath(path), *name, *s, *cmd, *q;
    int i;
    if (!abs) die("no such file: %s", path);
    vm_init(c, guest, &m);
    vm_start(&m);
    name = abs;
    for (s = abs; *s; s++) if ((*s == '/' || *s == '\\') && s[1]) name = s + 1;
    if (ssh_run(&m, "mkdir -p /tmp/goliath", NULL)) die("cannot prepare guest");
    list_add(&a, "scp");
    list_add(&a, "-q");
    ssh_opts(&m, &a, "-P");
    list_add(&a, abs);
    s = fmt("%s@127.0.0.1:/tmp/goliath/", m.user);
    list_add(&a, s);
    free(s);
    if (sp(&a, NULL, 0)) die("copy to guest failed");
    s = fmt("/tmp/goliath/%s", name);
    q = shq(s);
    cmd = fmt("chmod +x %s && %s", q, q);
    for (i = 0; i < nargs; i++) {
        char *x = shq(args[i]), *n = fmt("%s %s", cmd, x);
        free(cmd); free(x); cmd = n;
    }
    i = ssh_run(&m, cmd, NULL);
    free(cmd); free(q); free(s); free(abs);
    return i;
}

int cmd_vm(cfg_t *c, int argc, char **argv) {
    vm_t m;
    const char *op;
    if (argc < 2) die("usage: goliath vm setup|start|stop|status|exec bsd|linux [FILE ARGS]");
    op = argv[0];
    if (!strcmp(op, "exec")) {
        if (argc < 3) die("usage: goliath vm exec GUEST FILE [ARGS]");
        return vm_run(c, argv[1], argv[2], argv + 3, argc - 3);
    }
    vm_init(c, argv[1], &m);
    if (!strcmp(op, "setup")) vm_setup(&m);
    else if (!strcmp(op, "start")) vm_start(&m);
    else if (!strcmp(op, "status")) puts(running(&m) ? "running" :
                                         plat_exists(m.disk) ? "stopped" : "not set up");
    else if (!strcmp(op, "stop")) {
        if (!running(&m)) { puts("not running"); return 0; }
        ssh_run(&m, m.poweroff, NULL);
        {
            int i;
            for (i = 0; i < 10 && running(&m); i++) NAP();
        }
        if (running(&m)) {
            FILE *f = fopen(m.pid, "r");
            char pid[32] = "";
            if (f) { if (!fgets(pid, sizeof pid, f)) pid[0] = 0; fclose(f); }
            pid[strcspn(pid, "\r\n")] = 0;
            if (*pid) {
                list_t a = {0};
                if (plat_host() == GOL_HOST_WINDOWS) {
                    list_add(&a, "taskkill"); list_add(&a, "/f"); list_add(&a, "/pid");
                } else list_add(&a, "kill");
                list_add(&a, pid);
                sp(&a, NULL, 0);
            }
        }
        remove(m.pid);
    } else die("unknown vm command: %s", op);
    return 0;
}
