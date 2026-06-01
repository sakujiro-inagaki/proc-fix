/*
 * proc-fix C shim.
 *
 * Thin wrappers over POSIX process management (posix_spawn, waitpid,
 * kill, sigaction, fdopen) so the Fix side can stay in portable FFI
 * territory: fixed scalar args, flat NUL-separated string buffers, and
 * out-parameters written into Fix-owned arrays. No structs, no linked
 * lists, no C macros cross the FFI boundary.
 *
 * Error-reporting contract:
 *   - Functions that can fail return -1 (or NULL) and leave `errno` set
 *     as libc did. Fix-side callers read errno via `fix_proc_last_errno`
 *     and format it via `fix_proc_strerror`.
 *
 * The W* status-decoding functions wrap the `WIF*` / `W*` macros, which
 * cannot be called through plain FFI.
 *
 * Single-threaded assumption: Fix's `Std` is single-threaded, so the
 * cwd save/chdir/restore dance in `fix_proc_spawn` is race-free, and the
 * SIGCHLD flag needs no locking.
 */

#define _GNU_SOURCE
#include <spawn.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

extern char **environ;

/* ---------- errno + strerror ---------- */

int fix_proc_last_errno(void) {
    return errno;
}

/*
 * Write a human-readable description of `errnum` into `buf`. Hides the
 * GNU vs XSI `strerror_r` signature difference. `buflen` must be >= 2.
 */
void fix_proc_strerror(int errnum, char *buf, size_t buflen) {
    if (buflen == 0) return;
    buf[0] = '\0';
#if defined(__APPLE__) || (defined(__GLIBC__) && !defined(_GNU_SOURCE)) || \
    (defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L && !defined(_GNU_SOURCE))
    int rc = strerror_r(errnum, buf, buflen);
    if (rc != 0) {
        snprintf(buf, buflen, "errno %d", errnum);
    }
#elif defined(_GNU_SOURCE)
    char *msg = strerror_r(errnum, buf, buflen);
    if (msg != buf) {
        size_t n = strlen(msg);
        if (n >= buflen) n = buflen - 1;
        memcpy(buf, msg, n);
        buf[n] = '\0';
    }
#else
    const char *msg = strerror(errnum);
    snprintf(buf, buflen, "%s", msg ? msg : "unknown error");
#endif
}

/* ---------- small sleep (poll loop granularity) ---------- */

void fix_proc_sleep_ms(int ms) {
    if (ms <= 0) return;
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

/* ---------- fdopen wrapper ---------- */

FILE *fix_proc_fdopen(int fd, const char *mode) {
    return fdopen(fd, mode);
}

/* ---------- string-buffer helper ---------- */

/*
 * Return a pointer to the `idx`-th NUL-terminated string inside a flat
 * buffer of concatenated, NUL-terminated strings. The caller guarantees
 * at least `idx + 1` strings are present.
 */
static const char *nth_str(const char *buf, int idx) {
    const char *p = buf;
    for (int i = 0; i < idx; i++) {
        p += strlen(p) + 1;
    }
    return p;
}

/* Build a NULL-terminated char* array from `count` NUL-separated strings
 * in `buf`, optionally reserving `prefix` extra leading slots. Returns a
 * malloc'd array (caller frees) or NULL on OOM. */
static char **build_argv(const char *buf, int count, const char *arg0) {
    int extra = (arg0 != NULL) ? 1 : 0;
    char **vec = (char **)malloc(sizeof(char *) * (size_t)(count + extra + 1));
    if (vec == NULL) return NULL;
    int n = 0;
    if (arg0 != NULL) {
        vec[n++] = (char *)arg0;
    }
    const char *p = buf;
    for (int i = 0; i < count; i++) {
        vec[n++] = (char *)p;
        p += strlen(p) + 1;
    }
    vec[n] = NULL;
    return vec;
}

/* Build envp from `count` "KEY=VAL" entries in `buf`. If `inherit` is
 * non-zero, the given pairs precede a copy of `environ` (so the pairs
 * take precedence under getenv's first-match rule). Returns a malloc'd
 * NULL-terminated array (caller frees) or NULL on OOM. */
static char **build_envp(const char *buf, int count, int inherit) {
    int env_count = 0;
    if (inherit) {
        for (char **e = environ; *e != NULL; e++) env_count++;
    }
    char **vec = (char **)malloc(sizeof(char *) * (size_t)(count + env_count + 1));
    if (vec == NULL) return NULL;
    int n = 0;
    const char *p = buf;
    for (int i = 0; i < count; i++) {
        vec[n++] = (char *)p;
        p += strlen(p) + 1;
    }
    if (inherit) {
        for (char **e = environ; *e != NULL; e++) {
            vec[n++] = *e;
        }
    }
    vec[n] = NULL;
    return vec;
}

/* ---------- spawn ---------- */

/*
 * Action codes for each stdio stream:
 *   0 = inherit, 1 = pipe, 2 = null (/dev/null), 3 = file.
 *
 * `bufs` is a single flat buffer of NUL-terminated strings, in order:
 *   [0] program, [1] cwd, [2] stdin path, [3] stdout path, [4] stderr path,
 *   then `argc` argument strings, then `envc` "KEY=VAL" entries.
 * An empty string means "unset" (no cwd / not a file action).
 *
 * `out4` is a 4-element int64 array: on success [0] = pid, [1..3] = the
 * parent-side pipe fds for stdin (write end), stdout (read end), stderr
 * (read end), each -1 when the corresponding stream is not a pipe.
 *
 * A single input buffer and a single output array keep the Fix-side FFI
 * marshalling shallow (one borrow + one mutate), which both reads
 * cleanly and avoids deep closure nesting.
 *
 * Returns 0 on success, -1 on failure with errno set.
 */
int fix_proc_spawn(
    const char *bufs, int argc, int envc, int env_inherit,
    int in_action, int in_append,
    int out_action, int out_append,
    int err_action, int err_append,
    long long *out4)
{
    (void)in_append; /* stdin never appends; kept for FFI arg symmetry */
    out4[1] = -1;
    out4[2] = -1;
    out4[3] = -1;

    const char *program = nth_str(bufs, 0);
    const char *cwd     = nth_str(bufs, 1);
    const char *in_path = nth_str(bufs, 2);
    const char *out_path = nth_str(bufs, 3);
    const char *err_path = nth_str(bufs, 4);
    const char *argv_buf = nth_str(bufs, 5);
    const char *env_buf  = nth_str(bufs, 5 + argc);
    if (*cwd == '\0') cwd = NULL;

    int pipe_in[2]  = {-1, -1};
    int pipe_out[2] = {-1, -1};
    int pipe_err[2] = {-1, -1};
    int rc = -1;
    int saved_errno = 0;

    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    int fa_init = 0, attr_init = 0;
    char **argv = NULL;
    char **envp = NULL;

    /* cwd handling: save and chdir in the (single-threaded) parent,
     * restore after spawn. Portable across Linux/macOS without relying
     * on addchdir_np. */
    char cwd_save[4096];
    int did_chdir = 0;
    if (cwd != NULL) {
        if (getcwd(cwd_save, sizeof(cwd_save)) == NULL) { saved_errno = errno; goto done; }
        if (chdir(cwd) != 0) { saved_errno = errno; goto done; }
        did_chdir = 1;
    }

    if (posix_spawn_file_actions_init(&fa) != 0) { saved_errno = errno; goto done; }
    fa_init = 1;
    if (posix_spawnattr_init(&attr) != 0) { saved_errno = errno; goto done; }
    attr_init = 1;

    /* Place the child in its own process group (pgid = child pid). */
    if (posix_spawnattr_setpgroup(&attr, 0) != 0) { saved_errno = errno; goto done; }
    if (posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP) != 0) {
        saved_errno = errno; goto done;
    }

    /* ---- stdin (fd 0) ---- */
    if (in_action == 1) {
        if (pipe(pipe_in) != 0) { saved_errno = errno; goto done; }
        /* child reads pipe_in[0]; parent writes pipe_in[1] */
        posix_spawn_file_actions_adddup2(&fa, pipe_in[0], 0);
        posix_spawn_file_actions_addclose(&fa, pipe_in[0]);
        posix_spawn_file_actions_addclose(&fa, pipe_in[1]);
    } else if (in_action == 2) {
        posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    } else if (in_action == 3) {
        posix_spawn_file_actions_addopen(&fa, 0, in_path, O_RDONLY, 0);
    }

    /* ---- stdout (fd 1) ---- */
    if (out_action == 1) {
        if (pipe(pipe_out) != 0) { saved_errno = errno; goto done; }
        /* child writes pipe_out[1]; parent reads pipe_out[0] */
        posix_spawn_file_actions_adddup2(&fa, pipe_out[1], 1);
        posix_spawn_file_actions_addclose(&fa, pipe_out[0]);
        posix_spawn_file_actions_addclose(&fa, pipe_out[1]);
    } else if (out_action == 2) {
        posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    } else if (out_action == 3) {
        int flags = O_WRONLY | O_CREAT | (out_append ? O_APPEND : O_TRUNC);
        posix_spawn_file_actions_addopen(&fa, 1, out_path, flags, 0644);
    }

    /* ---- stderr (fd 2) ---- */
    if (err_action == 1) {
        if (pipe(pipe_err) != 0) { saved_errno = errno; goto done; }
        posix_spawn_file_actions_adddup2(&fa, pipe_err[1], 2);
        posix_spawn_file_actions_addclose(&fa, pipe_err[0]);
        posix_spawn_file_actions_addclose(&fa, pipe_err[1]);
    } else if (err_action == 2) {
        posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    } else if (err_action == 3) {
        int flags = O_WRONLY | O_CREAT | (err_append ? O_APPEND : O_TRUNC);
        posix_spawn_file_actions_addopen(&fa, 2, err_path, flags, 0644);
    }

    argv = build_argv(argv_buf, argc, program);
    if (argv == NULL) { saved_errno = ENOMEM; goto done; }
    envp = build_envp(env_buf, envc, env_inherit);
    if (envp == NULL) { saved_errno = ENOMEM; goto done; }

    {
        pid_t pid = 0;
        int sp = posix_spawnp(&pid, program, &fa, &attr, argv, envp);
        if (sp != 0) {
            /* posix_spawnp returns the error number directly. */
            saved_errno = sp;
            goto done;
        }
        out4[0] = (long long)pid;
        /* Hand parent-side pipe ends back; close the child-side ends. */
        if (in_action == 1)  { close(pipe_in[0]);  out4[1] = pipe_in[1]; }
        if (out_action == 1) { close(pipe_out[1]); out4[2] = pipe_out[0]; }
        if (err_action == 1) { close(pipe_err[1]); out4[3] = pipe_err[0]; }
        rc = 0;
    }

done:
    if (rc != 0) {
        /* failure: close any pipe fds we created */
        if (pipe_in[0]  >= 0) close(pipe_in[0]);
        if (pipe_in[1]  >= 0) close(pipe_in[1]);
        if (pipe_out[0] >= 0) close(pipe_out[0]);
        if (pipe_out[1] >= 0) close(pipe_out[1]);
        if (pipe_err[0] >= 0) close(pipe_err[0]);
        if (pipe_err[1] >= 0) close(pipe_err[1]);
    }
    if (did_chdir) {
        /* Best-effort restore; ignore failure (nothing sensible to do). */
        if (chdir(cwd_save) != 0) { /* ignore */ }
    }
    free(argv);
    free(envp);
    if (fa_init) posix_spawn_file_actions_destroy(&fa);
    if (attr_init) posix_spawnattr_destroy(&attr);
    if (rc != 0) errno = saved_errno;
    return rc;
}

/* ---------- waitpid / kill ---------- */

/*
 * Wait for `pid`. `flags`: 0 = blocking, 1 = WNOHANG. Writes the raw
 * status into `*out_status`. Returns 1 if the child terminated (status
 * valid), 0 if still running (WNOHANG only), -1 on error (errno set).
 */
int fix_proc_waitpid(long long pid, int flags, int *out_status) {
    int wflags = (flags == 1) ? WNOHANG : 0;
    int status = 0;
    pid_t r = waitpid((pid_t)pid, &status, wflags);
    if (r < 0) {
        return -1;
    }
    if (r == 0) {
        return 0; /* still running (WNOHANG) */
    }
    *out_status = status;
    return 1;
}

int fix_proc_kill(long long pid, int sig) {
    return kill((pid_t)pid, sig);
}

/* ---------- raw-status decoding (WIF* macros) ---------- */

int fix_proc_wifexited(int status)   { return WIFEXITED(status) ? 1 : 0; }
int fix_proc_wexitstatus(int status) { return WEXITSTATUS(status); }
int fix_proc_wifsignaled(int status) { return WIFSIGNALED(status) ? 1 : 0; }
int fix_proc_wtermsig(int status)    { return WTERMSIG(status); }
int fix_proc_wcoredump(int status) {
#ifdef WCOREDUMP
    return WCOREDUMP(status) ? 1 : 0;
#else
    (void)status;
    return 0;
#endif
}
int fix_proc_wifstopped(int status)  { return WIFSTOPPED(status) ? 1 : 0; }
int fix_proc_wstopsig(int status)    { return WSTOPSIG(status); }

/* ---------- SIGCHLD handler: async-signal-safe flag ---------- */

static volatile sig_atomic_t g_sigchld_flag = 0;

static void fix_proc__sigchld_handler(int sig) {
    (void)sig;
    g_sigchld_flag = 1;
}

int fix_proc_install_sigchld_handler(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = fix_proc__sigchld_handler;
    sigemptyset(&sa.sa_mask);
    /* SA_RESTART so blocking syscalls restart rather than fail with EINTR;
     * SA_NOCLDSTOP so we are not notified for mere stop/continue, only
     * actual child termination. */
    sa.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    if (sigaction(SIGCHLD, &sa, 0) != 0) {
        return -1;
    }
    return 0;
}

/* Test-and-clear the flag. `sig_atomic_t` read/write is async-signal-safe;
 * repeated SIGCHLDs coalesce into a single observed `true`. */
int fix_proc_check_sigchld_flag(void) {
    if (g_sigchld_flag != 0) {
        g_sigchld_flag = 0;
        return 1;
    }
    return 0;
}

void fix_proc_ignore_sigpipe(void) {
    signal(SIGPIPE, SIG_IGN);
}

/* ---------- signal-constant accessors (platform-variant signals) ---- */

int fix_proc_SIGCHLD(void) { return SIGCHLD; }
int fix_proc_SIGUSR1(void) { return SIGUSR1; }
int fix_proc_SIGUSR2(void) { return SIGUSR2; }
