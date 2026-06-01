# proc-fix

POSIX child-process management for the [Fix programming language](https://github.com/tttmmmyyyy/fixlang). Spawn child processes, redirect their stdin/stdout/stderr, wait for them (blocking / non-blocking / with a timeout), send signals, and shut them down gracefully. Child pipe endpoints are exposed as `Std::IO::IOHandle`s, so the full `Std::IO` byte API plus the [io-fix](https://github.com/sakujiro-inagaki/io-fix) `ByteStream` trait work directly against a child's streams.

Built on `posix_spawn` + `waitpid` via a small C shim. For now the modules live under the `Yaynu.Proc.*` namespace while the API stabilizes; the public surface is namespace-prefix-free so a future standalone release is a one-line rename.

## Scope

**In scope (v0.1):**

- `Command` builder: program, args, environment (inherit / inherit-with / clear), working directory, per-stream stdio.
- `Stdio` redirection modes: `inherit`, `pipe` (parent gets an `IOHandle`), `null` (`/dev/null`), `file(path, append)`.
- Execution: `spawn` (returns a `Child`), `status` (run, reap, return `ExitStatus`), `output` (run, capture stdout/stderr, reap, return `Output`).
- `Child` lifecycle: `pid`, `take_stdin/stdout/stderr` (single-take ownership transfer), `wait`, `try_wait`, `wait_timeout`, `kill` / `terminate` / `signal`, and `shutdown` (SIGTERM → SIGKILL).
- `ExitStatus`: `exited` / `signaled` / `stopped` / `unknown`, with `is_success`, `code`, `to_string`.
- `Signal`: standard signal numbers (platform-correct `sigchld`), an opt-in async-signal-safe SIGCHLD flag, `ignore_sigpipe`, and signal name ↔ number helpers.
- Each child is placed in its own process group (`posix_spawnattr_setpgroup`).

**Not in scope (v0.1):**

- Windows — deferred to v0.2+.
- Automatic/background reaping inside the SIGCHLD handler (the caller drives reaping; see below).
- `pidfd` / `kqueue`-based waiting (`wait_timeout` is a bounded poll loop).
- ptrace, rlimits, chroot/namespaces, process-group manipulation beyond new-group-per-child.

## Prerequisites

- `libc` only. No `pkg-config`, no external libraries.
- Linux or macOS. Other POSIX platforms may work but are not tested.
- A C compiler (`cc` / `gcc` / `clang`); the build runs `scripts/build_shim.sh` automatically via `fixproj.toml`'s `preliminary_commands`. (Because of the preliminary command, the first `fix build`/`fix run`/`fix test` will prompt for approval, or pass `--allow-preliminary-commands`.)

## Add as a dependency

```toml
[[dependencies]]
name = "io"
version = "0.1.1"
git = { url = "https://github.com/sakujiro-inagaki/io-fix.git" }

[[dependencies]]
name = "proc"
version = "0.1.0"
git = { url = "https://github.com/sakujiro-inagaki/proc-fix.git" }
```

## Quick start

### Run a command and capture its output

```fix
module Main;

import Yaynu.Proc;
import Yaynu.Proc.Command;
import Yaynu.Proc.Child;

main : IO ();
main = do {
    let out = *Command::make("echo").with_arg("hello").output;
    // out.@stdout / out.@stderr are `Array U8`; out.@status is an ExitStatus.
    Std::IO::print(String::_unsafe_from_c_str(out.@stdout.push_back(0_U8))).lift;;
    Std::IO::println("status: " + out.@status.to_string).lift
}.to_result.bind(|r| match r {
    ok(_)    => pure(),
    err(msg) => Std::IO::eprintln("error: " + msg)
});
```

### Just the exit status

```fix
let status = *Command::make("sh").with_args(["-c", "exit 42"]).status;
// status.code == some(42); status.is_success == false
```

### Stream to a child via a stdin pipe

```fix
import Yaynu.Io.ByteStream;  // for write_bytes over an IOHandle

run : IOFail (Array U8);
run = (
    let child = *Command::make("cat")
        .with_stdin(Stdio::pipe())
        .with_stdout(Stdio::pipe())
        .spawn;

    // Take ownership of the parent-side handles.
    let (stdin_h, child)  = child.take_stdin;
    let (stdout_h, child) = child.take_stdout;

    // Write input, then CLOSE stdin so the child sees EOF.
    let _ = *(match stdin_h {
        some(h) => (
            ByteStream::write_bytes("ping\n".get_bytes.pop_back, h);;
            Std::IO::close_file(h).lift
        ),
        none() => throw $ "no stdin pipe"
    });

    // Read everything the child wrote back, then reap it.
    let bytes = *(match stdout_h {
        some(h) => Yaynu.Io::read_to_end(1024 * 1024, h),
        none() => throw $ "no stdout pipe"
    });
    let _ = *child.Child::wait;
    pure $ bytes
);
```

## Zombie-prevention wait policy

Every code path that observes a child's termination — `wait`, `try_wait`, `wait_timeout`, `status`, `output`, and `shutdown` — calls `waitpid` to reap the process, so no zombie remains. The one rule you must follow: **if you `spawn` a child, you must eventually wait for it** (directly, or via `status` / `output` / `shutdown`). A `Child` you spawn and then drop without waiting becomes a zombie.

For a supervisor that manages many children, the recommended main-loop pattern is the opt-in SIGCHLD flag plus per-child `try_wait`:

```fix
Signal::install_sigchld_handler;;   // once at startup; handler only sets a flag
// ... in the loop:
let any = *Signal::check_sigchld;   // test-and-clear; true if any child exited
if any {
    // reap whichever of your tracked children have exited
    let (status_opt, child) = *child.try_wait;
    // ...
};
```

The handler never reaps inside itself (that would not be async-signal-safe); it only raises a flag, and you reap explicitly. Repeated SIGCHLDs coalesce into a single observed `true`.

## SIGPIPE handling

Writing to a pipe whose reader (the child) has already exited raises `SIGPIPE`, which by default **terminates the writing process**. proc-fix does **not** change SIGPIPE for you — the host stays in control. If you write to child stdin pipes, call `Signal::ignore_sigpipe` once at startup so a dead reader yields an `EPIPE` *error* (a failed `IOFail`) instead of killing you:

```fix
Signal::ignore_sigpipe;;  // opt-in, once at startup
```

## Yaynu usage example: spawning a Worker process

Yaynu supervises a Worker Team / Chief Group of child processes. A typical worker launch — own process group, captured stdout for log streaming, SIGTERM-then-SIGKILL shutdown:

```fix
module Yaynu.Supervisor;

import Yaynu.Proc;
import Yaynu.Proc.Command;
import Yaynu.Proc.Child;
import Yaynu.Proc.Signal;

// Start one worker, returning its Child handle (with a live stdout pipe).
start_worker : String -> Array String -> IOFail Child;
start_worker = |worker_bin, worker_args| (
    Command::make(worker_bin)
        .with_args(worker_args)
        .with_env("YAYNU_ROLE", "worker")
        .with_stdout(Stdio::pipe())   // stream the worker's logs to the parent
        .with_stderr(Stdio::inherit())
        .spawn
);

// Cooperatively stop a worker: SIGTERM, up to 5s to exit, else SIGKILL.
stop_worker : Child -> IOFail ExitStatus;
stop_worker = |worker| worker.Child::shutdown(5000);

main : IO ();
main = (
    // Opt into the supervisor signal posture once.
    Signal::ignore_sigpipe;;            // surviving workers that close their pipe
    Signal::install_sigchld_handler;;   // wake on child exits

    do {
        let worker = *start_worker("./worker", ["--id", "1"]);
        Std::IO::eprintln("worker pid " + worker.Child::pid.to_string).lift;;
        // ... drive work, drain worker.@stdout, observe Signal::check_sigchld ...
        let status = *stop_worker(worker);
        Std::IO::eprintln("worker stopped: " + status.to_string).lift
    }.to_result.bind(|r| match r {
        ok(_)    => pure(),
        err(msg) => Std::IO::eprintln("supervisor error: " + msg)
    })
);
```

## Building and testing

```bash
fix test --allow-preliminary-commands      # unit + integration tests (spawns real coreutils)
fix run  -f examples/run_cmd.fix --allow-preliminary-commands -- echo hello
```

The test suite covers the `Command` builder, `ExitStatus`, signal constants, `status` exit codes, `output` capture, stdin pipes, timed waits, kill/shutdown (including a stubborn SIGTERM-ignoring child), the SIGCHLD flag, environment (`inherit_with` / `clear`), working-directory override, and file redirection (truncate / append).

## v0.1 limitations

- **POSIX only** — no Windows.
- **`output` drains sequentially** — stdout is read to EOF, then stderr. A child that emits enough to fill the stderr pipe buffer while stdout is still draining could deadlock. For large/interleaved output, spawn with explicit pipes and drain them yourself.
- **`wait_timeout` is a poll loop** with ~10 ms granularity; fine for supervision, not for sub-millisecond precision.
- **Working directory** is applied by `chdir` in the (single-threaded) parent around the spawn; correct under Fix's single-threaded `Std`, but not safe to call concurrently from multiple OS threads.
- **You must wait for every child you spawn**, or it becomes a zombie (see the wait policy above).
