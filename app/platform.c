#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE
#include <sys/stat.h>
#include <errno.h>
#include "app.h"

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define PATHSEP ';'
#else
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/wait.h>
#include <dirent.h>
#include <sys/utsname.h>
#define PATHSEP ':'
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifdef __FreeBSD__
#include <sys/types.h>
#include <sys/sysctl.h>
#endif
#endif

gol_host plat_host(void) {
#if defined(_WIN32)
    return GOL_HOST_WINDOWS;
#elif defined(__APPLE__)
    return GOL_HOST_MACOS;
#elif defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
    return GOL_HOST_BSD;
#else
    return GOL_HOST_LINUX;
#endif
}
gol_arch plat_arch(void) {
#if defined(__x86_64__) || defined(_M_X64)
    return GOL_ARCH_X86_64;
#elif defined(__aarch64__) || defined(_M_ARM64)
    return GOL_ARCH_ARM64;
#elif defined(__i386__) || defined(_M_IX86)
    return GOL_ARCH_X86;
#elif defined(__arm__)
    return GOL_ARCH_ARM;
#elif defined(__riscv) && __riscv_xlen == 64
    return GOL_ARCH_RISCV64;
#else
    return GOL_ARCH_UNKNOWN;
#endif
}
static const char *envor(const char *k) {
    const char *v = getenv(k);
    return v && *v ? v : NULL;
}
static const char *home(void) {
    const char *h = envor(plat_host() == GOL_HOST_WINDOWS ? "USERPROFILE" : "HOME");
    return h ? h : ".";
}
const char *plat_config_dir(void) {
    static char *d;
    if (d) return d;
    if (envor("GOLIATH_CONFIG_DIR")) return d = xstrdup(envor("GOLIATH_CONFIG_DIR"));
#ifdef _WIN32
    return d = fmt("%s/goliath", envor("APPDATA") ? envor("APPDATA") : home());
#else
    if (envor("XDG_CONFIG_HOME")) return d = fmt("%s/goliath", envor("XDG_CONFIG_HOME"));
    return d = fmt("%s/.config/goliath", home());
#endif
}
const char *plat_data_dir(void) {
    static char *d;
    if (d) return d;
    if (envor("GOLIATH_DATA_DIR")) return d = xstrdup(envor("GOLIATH_DATA_DIR"));
#ifdef _WIN32
    return d = fmt("%s/goliath/data", envor("LOCALAPPDATA") ? envor("LOCALAPPDATA") : home());
#else
    if (envor("XDG_DATA_HOME")) return d = fmt("%s/goliath", envor("XDG_DATA_HOME"));
    return d = fmt("%s/.local/share/goliath", home());
#endif
}
int plat_exists(const char *p) { struct stat s; return stat(p, &s) == 0; }
int plat_isdir(const char *p) {
    struct stat s;
    return stat(p, &s) == 0 && (s.st_mode & S_IFMT) == S_IFDIR;
}
int plat_mkdirs(const char *p) {
    char *c = xstrdup(p), *s;
    for (s = c + 1;; s++) {
        char ch = *s;
        if (ch == '/' || ch == '\\' || !ch) {
            *s = 0;
#ifdef _WIN32
            _mkdir(c);
#else
            mkdir(c, 0700);
#endif
            *s = ch;
            if (!ch) break;
        }
    }
    free(c);
    return plat_isdir(p) ? 0 : -1;
}
char *plat_abspath(const char *p) {
    if (!plat_exists(p)) return NULL;
#ifdef _WIN32
    { char b[4096];
      return GetFullPathNameA(p, sizeof b, b, NULL) ? xstrdup(b) : NULL; }
#else
    { char b[PATH_MAX];
      return realpath(p, b) ? xstrdup(b) : NULL; }
#endif
}
static int is_exec(const char *p) {
    if (plat_isdir(p)) return 0;
#ifdef _WIN32
    return plat_exists(p);
#else
    return access(p, X_OK) == 0;
#endif
}
char *plat_which(const char *prog) {
    static const char *const ext[] = {"", ".exe", ".bat", ".cmd"};
    size_t ne = plat_host() == GOL_HOST_WINDOWS ? 4 : 1, i;
    const char *path = getenv("PATH");
    if (strchr(prog, '/') || strchr(prog, '\\')) {
        for (i = 0; i < ne; i++) {
            char *f = fmt("%s%s", prog, ext[i]);
            if (is_exec(f)) return f;
            free(f);
        }
        return NULL;
    }
    while (path && *path) {
        const char *e = strchr(path, PATHSEP);
        int n = (int)(e ? e - path : (long)strlen(path));
        for (i = 0; i < ne; i++) {
            char *f = fmt("%.*s/%s%s", n, path, prog, ext[i]);
            if (n && is_exec(f)) return f;
            free(f);
        }
        path = e ? e + 1 : NULL;
    }
    return NULL;
}
char *plat_self_dir(void) {
    char b[4096] = {0}, *s;
#ifdef _WIN32
    if (!GetModuleFileNameA(NULL, b, sizeof b - 1)) return xstrdup(".");
#else
#ifdef __APPLE__
    { uint32_t n = sizeof b - 1; if (_NSGetExecutablePath(b, &n)) return xstrdup("."); }
#elif defined(__FreeBSD__)
    { int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1}; size_t n = sizeof b - 1;
      if (sysctl(mib, 4, b, &n, NULL, 0)) return xstrdup("."); }
#else
    if (readlink("/proc/self/exe", b, sizeof b - 1) <= 0) return xstrdup(".");
#endif
#endif
    for (s = b + strlen(b); s > b && *s != '/' && *s != '\\'; s--) {}
    *s = 0;
    return xstrdup(b);
}
void plat_setenv(const char *k, const char *v) {
#ifdef _WIN32
    SetEnvironmentVariableA(k, v);
    _putenv_s(k, v);
#else
    setenv(k, v, 1);
#endif
}
static void apply_env(const list_t *env) {
    size_t i;
    for (i = 0; env && i < env->n; i++) {
        char *k = xstrdup(env->v[i]), *eq = strchr(k, '=');
        if (eq) { *eq = 0; plat_setenv(k, eq + 1); }
        free(k);
    }
}
/* Symbolic links are removed, never followed. */
void plat_remove_tree(const char *p) {
#ifdef _WIN32
    WIN32_FIND_DATAA d;
    DWORD at = GetFileAttributesA(p);
    char *pat;
    HANDLE h;
    if (at == INVALID_FILE_ATTRIBUTES) return;
    SetFileAttributesA(p, at & ~FILE_ATTRIBUTE_READONLY);
    if (!(at & FILE_ATTRIBUTE_DIRECTORY)) { DeleteFileA(p); return; }
    if (!(at & FILE_ATTRIBUTE_REPARSE_POINT)) {
        pat = fmt("%s\\*", p);
        h = FindFirstFileA(pat, &d);
        free(pat);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (strcmp(d.cFileName, ".") && strcmp(d.cFileName, "..")) {
                    char *c = fmt("%s\\%s", p, d.cFileName);
                    plat_remove_tree(c);
                    free(c);
                }
            } while (FindNextFileA(h, &d));
            FindClose(h);
        }
    }
    RemoveDirectoryA(p);
#else
    struct stat s;
    if (lstat(p, &s)) return;
    if (S_ISDIR(s.st_mode)) {
        DIR *d = opendir(p);
        struct dirent *e;
        if (d) {
            while ((e = readdir(d)))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
                    char *c = fmt("%s/%s", p, e->d_name);
                    plat_remove_tree(c);
                    free(c);
                }
            closedir(d);
        }
        rmdir(p);
    } else unlink(p);
#endif
}
/* Is `pid` the process we started? Guards against reused PIDs. */
int plat_pid_matches(long pid, const char *needle) {
    if (!plat_pid_alive(pid)) return 0;
#ifdef _WIN32
    {
        char img[1024];
        DWORD n = sizeof img;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
        int ok = h && QueryFullProcessImageNameA(h, 0, img, &n) && strstr(img, "qemu");
        (void)needle;
        if (h) CloseHandle(h);
        return ok;
    }
#else
    {
        char *cmd, buf[8192];
        size_t n = 0, i;
        FILE *f;
        cmd = fmt("/proc/%ld/cmdline", pid);
        f = fopen(cmd, "rb");
        free(cmd);
        if (f) {
            n = fread(buf, 1, sizeof buf - 1, f);
            fclose(f);
            for (i = 0; i < n; i++) if (!buf[i]) buf[i] = ' ';
        } else {
            cmd = fmt("ps -p %ld -ww -o command=", pid);
            f = popen(cmd, "r");
            free(cmd);
            if (f) { n = fread(buf, 1, sizeof buf - 1, f); pclose(f); }
        }
        buf[n] = 0;
        return strstr(buf, needle) != NULL;
    }
#endif
}
int plat_jobs(void) {
#ifdef _WIN32
    SYSTEM_INFO si; GetSystemInfo(&si); return (int)si.dwNumberOfProcessors;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN); return n > 0 ? (int)n : 1;
#endif
}

#ifdef _WIN32
/* MSVCRT quoting rules: backslashes are literal unless they precede a quote. */
static void quote(char **o, const char *a) {
    size_t bs = 0;
    *(*o)++ = '"';
    for (; *a; a++) {
        if (*a == '\\') bs++;
        else {
            if (*a == '"') { size_t i; for (i = 0; i <= bs; i++) *(*o)++ = '\\'; }
            bs = 0;
        }
        *(*o)++ = *a;
    }
    while (bs--) *(*o)++ = '\\';
    *(*o)++ = '"';
}
int plat_spawn(char **argv, const list_t *env, const char *cwd, int detach,
               const char *logfile) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char *line, *o;
    size_t len = 1, i;
    DWORD code = 127;
    HANDLE log = INVALID_HANDLE_VALUE;
    list_t saved = {0};
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    for (i = 0; argv[i]; i++) len += 2 * strlen(argv[i]) + 3;
    o = line = malloc(len);
    if (!line) die("out of memory");
    for (i = 0; argv[i]; i++) { if (i) *o++ = ' '; quote(&o, argv[i]); }
    *o = 0;
    for (i = 0; env && i < env->n; i++) {
        char *k = xstrdup(env->v[i]), *eq = strchr(k, '='), *old;
        if (eq) *eq = 0;
        old = getenv(k);
        list_add(&saved, old ? (old = fmt("%s=%s", k, old)) : (old = fmt("%s=", k)));
        free(old); free(k);
    }
    apply_env(env);
    if (logfile) {
        SECURITY_ATTRIBUTES sa = {sizeof sa, NULL, TRUE};
        log = CreateFileA(logfile, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, 0, NULL);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = si.hStdError = log;
    }
    if (CreateProcessA(NULL, line, NULL, NULL, TRUE, detach ? DETACHED_PROCESS : 0,
                       NULL, cwd, &si, &pi)) {
        if (detach) code = 0;
        else { WaitForSingleObject(pi.hProcess, INFINITE); GetExitCodeProcess(pi.hProcess, &code); }
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    } else fprintf(stderr, "goliath: cannot start %s (error %lu)\n", argv[0], GetLastError());
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    apply_env(&saved);
    list_free(&saved);
    free(line);
    return (int)code;
}
int plat_shell(const char *cmd, const list_t *env, const char *cwd) {
    char *a[] = {"sh", "-c", (char *)cmd, NULL};
    return plat_spawn(a, env, cwd, 0, NULL);
}
int plat_pid_alive(long pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    DWORD c = 0;
    if (!h) return 0;
    GetExitCodeProcess(h, &c);
    CloseHandle(h);
    return c == STILL_ACTIVE;
}
#else
int plat_spawn(char **argv, const list_t *env, const char *cwd, int detach,
               const char *logfile) {
    pid_t pid;
    int st = 0;
    fflush(NULL);
    pid = fork();
    if (pid < 0) return 127;
    if (!pid) {
        if (cwd && chdir(cwd)) _exit(126);
        if (detach) setsid();
        if (logfile) {
            int fd = open(logfile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
        }
        apply_env(env);
        execvp(argv[0], argv);
        fprintf(stderr, "goliath: cannot start %s: %s\n", argv[0], strerror(errno));
        _exit(127);
    }
    if (detach) return 0;
    while (waitpid(pid, &st, 0) < 0)
        if (errno != EINTR) return 127;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}
int plat_shell(const char *cmd, const list_t *env, const char *cwd) {
    char *a[] = {"/bin/sh", "-ec", (char *)cmd, NULL};
    return plat_spawn(a, env, cwd, 0, NULL);
}
int plat_pid_alive(long pid) { return pid > 0 && kill((pid_t)pid, 0) == 0; }
#endif
