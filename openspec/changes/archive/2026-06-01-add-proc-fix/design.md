## Context

proc-fix is a new POSIX child-process management library for Fix, consumed by Yaynu to spawn and supervise its Worker Team / Chief Group processes. Fix's `Std` is single-threaded, which simplifies the spawn implementation (no thread-safety concerns around `fork`). The library wraps libc via a small C shim and bridges child pipe file descriptors into `io-fix` `IOHandle`s.

Constraints:
- Base-library policy: depend only on `Std` and `io-fix` (no Minilib).
- POSIX only (Linux, macOS) for v0.1; Windows deferred.
- Single C shim (`c_src/proc_shim.c`) compiled and linked by the Fix build.
- For now the library lives under the **`Yaynu` namespace** (modules `Yaynu.Proc.*`), even though it is designed for eventual standalone extraction.

## Goals / Non-Goals

**Goals:**
- Ergonomic `Command` builder → `spawn` / `output` / `status`.
- Pipe child stdio into `IOHandle`s for streaming I/O.
- Blocking, non-blocking, and timed waits, all reaping the child to avoid zombies.
- Signal sending plus a `shutdown` (SIGTERM → SIGKILL) helper.
- Async-signal-safe SIGCHLD flag hook and `ignore_sigpipe`, both opt-in.
- Each child placed in its own process group so the parent controls signal propagation.

**Non-Goals:**
- Automatic/background reaping inside the SIGCHLD handler (caller drives reaping).
- Process-group manipulation beyond the default new-group-per-child, ptrace, rlimits, chroot/namespaces (all v0.2+).
- Windows support.
- Default-on SIGPIPE ignoring (caller decides).

## Decisions

### Namespace: `Yaynu.Proc.*` for now

All modules live under `src/Yaynu/Proc.fix` and `src/Yaynu/Proc/*.fix`, exporting the `Yaynu.Proc` namespace (with `Yaynu.Proc.Signal`, `Yaynu.Proc.Internal`, `Yaynu.Proc.Ffi`). The public API surface (`Command`, `Stdio`, `Child`, `ExitStatus`, `Signal`) is identical to a standalone design; only the namespace prefix differs. This keeps a clean future rename to a top-level `Proc` when the library is extracted — the only churn is the namespace path.

*Alternative considered:* a top-level `Proc` namespace immediately. Rejected because the user wants it grouped under Yaynu while the API stabilizes.

### `posix_spawn` over `fork`+`execvp`

Use `posix_spawn` with `posix_spawn_file_actions_t` and `posix_spawnattr_t`. It is standardized, portable, and expresses fd setup (dup2/close) and process-group placement declaratively without hand-rolling the fragile post-`fork`/pre-`exec` window.

*Alternative considered:* `fork`+`execvp`. More flexible but error-prone; its main advantage (arbitrary child-side code) is unneeded here.

### Single shim function for spawn

`fix_proc_spawn` takes `argv`, `envp`, `cwd`, and per-stream `(action, path, append)` triples, returning the child PID and the parent-side fds for any piped streams (`-1` otherwise). Action codes: `0=inherit, 1=pipe, 2=null, 3=file`. The shim creates the pipes, wires `file_actions`, sets `posix_spawnattr_setpgroup` to a new group, spawns, then closes the child-side fds in the parent and returns the parent-side fds. This keeps all fd lifetime management on the C side where it is least error-prone.

### pipe direction and fd handoff

For stdin pipe: `pipe(p)`; child reads `p[0]` (dup2 onto fd 0), parent writes `p[1]`; child-side `p[1]` is closed, parent returns `p[1]`. For stdout/stderr the direction reverses: child writes `p[1]` (dup2 onto fd 1/2), parent reads `p[0]`; parent returns `p[0]`. The returned parent fd is opened as an `IOHandle` with mode `"w"` (stdin) or `"r"` (stdout/stderr).

### fd → IOHandle bridge

A small shim (`fix_proc_fdopen`) calls `fdopen(fd, mode)` and returns the `FILE*`, which `Std::IO::IOHandle::from_file_ptr` promotes to an `IOHandle`. Exposed as `Yaynu.Proc.Internal::fd_to_handle : I32 -> String -> IOFail IOHandle`. This mirrors the tcp-fix pattern. If io-fix already exposes an equivalent (`from_fd_with_mode`), prefer it; otherwise define it here.

### waitpid wrapper and ExitStatus decoding

`fix_proc_waitpid(pid, flags, out_status)` wraps `waitpid` (`flags`: `0` blocking, `1` `WNOHANG`). Return: `0` still running (non-blocking), `1` terminated, `-1` error. The raw status is decoded **in Fix** via small FFI helpers for `WIFEXITED`/`WEXITSTATUS`/`WIFSIGNALED`/`WTERMSIG`/`WCOREDUMP`/`WIFSTOPPED`/`WSTOPSIG` (these are macros, so they need C wrappers) into the `ExitStatus` union. `wait_timeout` is implemented as a poll loop: repeated `WNOHANG` waits with a short sleep until the deadline.

### SIGCHLD flag and SIGPIPE — async-signal-safe, opt-in

`fix_proc_install_sigchld_handler` installs a handler that only writes a `volatile sig_atomic_t` flag (no reaping, no `waitpid` in-handler). `fix_proc_check_sigchld_flag` reads and clears it. `fix_proc_ignore_sigpipe` sets `SIG_IGN` for SIGPIPE. Both are explicit calls the caller (Yaynu) makes; nothing is installed implicitly, so the library does not surprise hosts that manage signals themselves. This matches term-fix's SIGWINCH approach.

### `Child` mutability and handle ownership

`Child` is a `box struct` holding `pid` and three `Option IOHandle` fields. `take_*` returns `(Option IOHandle, Child)`, clearing the field in the returned `Child` so a second take yields `none`. Wait functions that may transition state (`try_wait`, `wait_timeout`) likewise return the updated `Child`.

## Risks / Trade-offs

- **`WIF*` macros are not callable via plain FFI** → provide thin C wrappers (`fix_proc_wifexited`, etc.) in the shim and call those.
- **`sigchld` differs by platform (17 Linux / 20 macOS)** → expose the constant from a C-resolved value rather than hardcoding, so the right number is used at build time.
- **`wait_timeout` poll loop adds latency/CPU** → bounded by a small sleep granularity; acceptable for supervisory use. A `pidfd`/`kqueue` approach is a v0.2 optimization.
- **SIGPIPE on pipe writes to a dead child kills the parent by default** → documented loudly in README; `ignore_sigpipe` provided but left opt-in so the host stays in control.
- **No automatic reaping** → if the caller never waits, zombies accumulate. Mitigated by documenting the `check_sigchld` + `try_wait` main-loop pattern and by `status`/`output`/`shutdown` always reaping.
- **Inherited fds leaking into children** (e.g. UDS) → rely on `O_CLOEXEC` at the libc/io-fix layer; proc-fix only sets up fds 0/1/2 explicitly. Flagged for verification during implementation.

## Open Questions

- Does the current `io-fix` already provide a public fd→`IOHandle` constructor? If yes, reuse it and drop the local `fix_proc_fdopen` shim.
- Should `output` read stdout/stderr concurrently to avoid deadlock when both pipes fill? For v0.1, drain sequentially after the process exits (or use non-blocking reads); revisit if large-output children deadlock.
