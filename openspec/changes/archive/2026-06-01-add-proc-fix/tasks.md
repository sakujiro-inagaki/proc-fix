## 1. Project scaffolding

- [x] 1.1 Create `fixproj.toml` for `proc-fix` v0.1, declaring the `io-fix` git dependency and the C build hook
- [x] 1.2 Create `scripts/build_shim.sh` to compile `c_src/proc_shim.c` and wire it into the Fix build/link step
- [x] 1.3 Create the `src/Yaynu/Proc.fix` facade module and empty submodule files under `src/Yaynu/Proc/` (`Stdio`, `Command`, `Child`, `Signal`, `Internal`, `Ffi`) exporting the `Yaynu.Proc.*` namespace
- [x] 1.4 Add `.gitignore` entries for build artifacts and confirm `fix build` succeeds on the empty skeleton

## 2. C shim and FFI declarations

- [x] 2.1 Implement `fix_proc_spawn` in `c_src/proc_shim.c` using `posix_spawn` + `posix_spawn_file_actions` + `posix_spawnattr_setpgroup` (new process group), handling inherit/pipe/null/file actions and returning pid + parent-side pipe fds
- [x] 2.2 Implement `fix_proc_waitpid` (blocking and `WNOHANG`) and `fix_proc_kill`
- [x] 2.3 Implement `WIF*`/`WEXITSTATUS`/`WTERMSIG`/`WCOREDUMP`/`WSTOPSIG` wrapper functions for raw-status decoding
- [x] 2.4 Implement `fix_proc_install_sigchld_handler`, `fix_proc_check_sigchld_flag` (async-signal-safe `volatile sig_atomic_t` flag), and `fix_proc_ignore_sigpipe`
- [x] 2.5 Implement `fix_proc_fdopen` (fd → `FILE*`) and expose platform `sigchld` value resolution
- [x] 2.6 Declare all shim functions in `src/Yaynu/Proc/Ffi.fix`

## 3. Pure types and builder (process-spawn)

- [x] 3.1 Define `Stdio` union (`inherit`/`pipe`/`null`/`file(path, append)`) in `Yaynu/Proc/Stdio.fix`
- [x] 3.2 Define `EnvSetting` union (`inherit`/`inherit_with`/`clear`) and `Command` struct in `Yaynu/Proc/Command.fix`
- [x] 3.3 Implement `Command::make` and builder functions (`with_arg`, `with_args`, `with_env`, `with_env_setting`, `with_cwd`, `with_stdin`, `with_stdout`, `with_stderr`)
- [x] 3.4 Unit-test the builder chain and defaults (matches process-spawn "Command construction"/"Stdio redirection modes" scenarios)

## 4. ExitStatus (process-lifecycle)

- [x] 4.1 Define `ExitStatus` union (`exited`/`signaled`/`stopped`/`unknown`) in `Yaynu/Proc/Child.fix`
- [x] 4.2 Implement raw-status → `ExitStatus` decoding using the `WIF*` FFI wrappers
- [x] 4.3 Implement `is_success`, `code`, `to_string`
- [x] 4.4 Unit-test each `ExitStatus` variant (success, non-zero, signaled-no-code, to_string text)

## 5. Spawn → wait core (process-spawn + process-lifecycle)

- [x] 5.1 Implement env/argv/cwd marshalling (`Array String` → NULL-terminated C arrays) for `spawn`
- [x] 5.2 Implement `Command::spawn` returning `Child` (pid + optional handles), surfacing spawn failure as `IOFail`
- [x] 5.3 Implement `Child::pid` and `Child::wait` (blocking, reaps)
- [x] 5.4 Implement `Command::status` (spawn → wait → status)
- [x] 5.5 Integration-test `echo`, `false` (exit 1), `sh -c "exit 42"` via `status`

## 6. Smoke example

- [x] 6.1 Implement `examples/run_cmd.fix <cmd> [args...]` that runs a command and prints output
- [x] 6.2 Verify it runs a simple command end-to-end

## 7. Pipe I/O and IOHandle bridge (process-spawn + process-lifecycle)

- [x] 7.1 Implement `Yaynu.Proc.Internal::fd_to_handle : I32 -> String -> IOFail IOHandle` (reuse io-fix's constructor if available, else `fix_proc_fdopen` + `from_file_ptr`)
- [x] 7.2 Populate `Child` stdin/stdout/stderr `IOHandle`s from pipe fds after spawn (correct `"r"`/`"w"` modes)
- [x] 7.3 Implement `take_stdin`/`take_stdout`/`take_stderr` with single-take ownership semantics
- [x] 7.4 Implement `Command::output` (capture stdout/stderr, wait, reap, return `Output`)
- [x] 7.5 Integration-test stdin pipe (`cat`: write to stdin, read stdout), `echo`.output stdout `"hello\n"`

## 8. Non-blocking and timed waits (process-lifecycle)

- [x] 8.1 Implement `Child::try_wait` (`WNOHANG`, returns `(Option ExitStatus, Child)`, reaps on exit)
- [x] 8.2 Implement `Child::wait_timeout(ms)` as a bounded poll loop
- [x] 8.3 Integration-test `sleep 10` + `wait_timeout(100)` returns `none`; quick process returns `some`

## 9. Signals and shutdown (process-lifecycle + process-signals)

- [x] 9.1 Implement `Child::kill`/`terminate`/`signal`
- [x] 9.2 Implement `Child::shutdown(timeout_ms)` (SIGTERM → wait → SIGKILL)
- [x] 9.3 Integration-test kill-then-wait reaps with `signaled` status; `shutdown` for both prompt-exit and stubborn processes
- [x] 9.4 Confirm no zombies remain after kill/shutdown paths

## 10. Signal module (process-signals)

- [x] 10.1 Define signal constants in `Yaynu/Proc/Signal.fix` (platform-correct `sigchld`)
- [x] 10.2 Implement `install_sigchld_handler`, `check_sigchld`, `ignore_sigpipe`
- [x] 10.3 Implement `name_to_number` / `number_to_name`
- [x] 10.4 Integration-test SIGCHLD flag is raised on child exit and clears after observation

## 11. Environment, cwd, file redirection (process-spawn)

- [x] 11.1 Verify `inherit_with` / `clear` env behavior end-to-end (`printenv FOO` with `with_env`)
- [x] 11.2 Verify `with_cwd` (`pwd` in `/tmp` → `/tmp\n`)
- [x] 11.3 Verify `Stdio::file` redirection (truncate and append modes)

## 12. Documentation and completion

- [x] 12.1 Write `README.md`: scope (POSIX child-process management), io-fix dependency, quick start (simple run / capture output / stdin pipe), zombie-prevention wait policy, SIGPIPE handling, v0.1 limitations
- [x] 12.2 Add the Yaynu usage example (spawning a Worker process) to `README.md`
- [x] 12.3 Run `fix test` and ensure all tests are green
- [x] 12.4 Verify all 7 completion criteria (green tests, run_cmd works, pipe I/O works, no zombies, shutdown works, SIGCHLD flag works, README has Yaynu example)
