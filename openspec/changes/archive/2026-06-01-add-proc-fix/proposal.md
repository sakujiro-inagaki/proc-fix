## Why

Yaynu needs to spawn and manage its Worker Team / Chief Group processes: start child processes, redirect their stdin/stdout/stderr, wait for them to exit (blocking / non-blocking / with timeout), send signals, and gracefully shut them down. There is no Fix library that wraps POSIX process management with an ergonomic, `IOHandle`-based pipe API, so proc-fix provides this foundation.

The library targets standalone reuse in the future, but for now it lives under the `Yaynu` namespace (modules under `Yaynu.Proc`) to keep it aligned with the consuming project while the API stabilizes.

## What Changes

- New Fix library `proc-fix` (v0.1), POSIX-only (Linux / macOS); Windows deferred to v0.2.
- `Command` builder for constructing child processes: program, args, env (inherit / inherit-with / clear), working directory, and per-stream stdio redirection.
- `Stdio` redirection modes: `inherit`, `pipe` (parent gets an `IOHandle`), `null` (`/dev/null`), `file` (path + append).
- Spawning entry points: `spawn` (returns `Child`), `output` (run to completion, collect stdout/stderr), `status` (run to completion, return exit status only).
- `Child` lifecycle: `pid`, `take_stdin/stdout/stderr` (ownership-transfer handle extraction), `wait`, `try_wait`, `wait_timeout`, signal sending (`kill`/`terminate`/`signal`), and `shutdown` (SIGTERM then SIGKILL on timeout).
- `ExitStatus` representation: `exited` / `signaled` / `stopped` / `unknown`, with `is_success`, `code`, `to_string`.
- `Signal` constants and helpers: standard signal numbers, an async-signal-safe SIGCHLD flag handler, `ignore_sigpipe`, and signal name ↔ number conversion.
- C shim (`proc_shim.c`) using `posix_spawn` + `posix_spawn_file_actions` for spawning, `waitpid` for reaping, `kill` for signals, and a `fdopen`-based fd→`IOHandle` bridge. Each child is placed in its own process group (`posix_spawnattr_setpgroup`).
- Depends on `io-fix` only (no Minilib), per the base-library policy.

## Capabilities

### New Capabilities
- `process-spawn`: The `Command` builder, `Stdio` redirection modes, environment / cwd configuration, and the `spawn` / `output` / `status` execution entry points (including `Output`).
- `process-lifecycle`: The `Child` handle, stdio handle extraction, exit-waiting (`wait` / `try_wait` / `wait_timeout`), signal sending, `shutdown`, zombie reaping guarantees, and the `ExitStatus` type.
- `process-signals`: `Signal` constants, the async-signal-safe SIGCHLD handler + flag check, `ignore_sigpipe`, and signal name ↔ number helpers.

### Modified Capabilities
<!-- None — this is a greenfield library. -->

## Impact

- New repository scaffolding: `fixproj.toml`, `src/Yaynu/Proc.fix` facade plus `Yaynu/Proc/{Stdio,Command,Child,Signal,Internal,Ffi}.fix`, `c_src/proc_shim.c`, `scripts/build_shim.sh`, `tests/ProcTest.fix`, `examples/run_cmd.fix`, `README.md`.
- New dependency on `io-fix` (`https://github.com/sakujiro-inagaki/io-fix`) for fd→`IOHandle` conversion.
- New C build step compiling `proc_shim.c` and linking it into the Fix build.
- POSIX-only; no behavior on Windows in v0.1.
- Caller (Yaynu) is responsible for calling `ignore_sigpipe` and for driving reaping via `check_sigchld` + `try_wait` in its main loop.
