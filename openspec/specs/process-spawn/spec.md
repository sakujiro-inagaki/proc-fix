# process-spawn Specification

## Purpose

Describing and launching child processes via a `Command` builder, including argument, environment, working-directory, and stdio configuration, plus the `spawn`/`status`/`output` execution entry points.

## Requirements

### Requirement: Command construction via builder

The library SHALL provide a `Command` builder type for describing a child process. `Command::make` SHALL create a command from a program name alone, with empty args, inherited environment, no working-directory override, and `inherit` stdio for all three streams. Builder functions SHALL return a new `Command` and SHALL NOT mutate shared state observably.

The builder SHALL provide: `with_arg`, `with_args`, `with_env` (single key/value, additive over the current setting), `with_env_setting`, `with_cwd`, `with_stdin`, `with_stdout`, and `with_stderr`.

#### Scenario: Minimal command

- **WHEN** `Command::make("echo")` is constructed
- **THEN** its program is `"echo"`, its args are empty, its env is `inherit`, its cwd is `none`, and all of stdin/stdout/stderr are `inherit`

#### Scenario: Chained argument building

- **WHEN** `Command::make("sh").with_args(["-c", "exit 42"])` is constructed
- **THEN** the resulting command's args are `["-c", "exit 42"]` in order and the program is unchanged

#### Scenario: Single argument append

- **WHEN** `with_arg("hello")` is applied to a command with args `["a"]`
- **THEN** the resulting args are `["a", "hello"]`

### Requirement: Stdio redirection modes

The library SHALL provide a `Stdio` type with four modes: `inherit` (share the parent's stream), `pipe` (connect to the parent via a pipe exposed later as an `IOHandle`), `null` (`/dev/null`), and `file(path, append)` (redirect to a file, truncating when `append` is false and appending when true). Each of stdin, stdout, and stderr SHALL be configurable independently.

#### Scenario: Default is inherit

- **WHEN** a command is created with `Command::make`
- **THEN** each stream defaults to `Stdio::inherit`

#### Scenario: Per-stream override

- **WHEN** `with_stdout(Stdio::pipe())` is applied
- **THEN** only stdout becomes `pipe` and stdin/stderr remain unchanged

#### Scenario: File redirection carries path and append flag

- **WHEN** `with_stdout(Stdio::file("/tmp/out.log", true))` is applied
- **THEN** stdout is `file` with path `/tmp/out.log` and append `true`

### Requirement: Environment configuration

The library SHALL provide an `EnvSetting` type with three modes: `inherit` (use the parent environment), `inherit_with(pairs)` (parent environment plus/overridden by the given key/value pairs), and `clear(pairs)` (only the given pairs, with no inherited variables). `with_env(key, value)` SHALL add a single variable on top of the current setting, preserving the inherit-vs-clear base.

#### Scenario: Add a variable to inherited environment

- **WHEN** `Command::make("printenv").with_arg("FOO").with_env("FOO", "bar")` runs via `output`
- **THEN** the child sees `FOO=bar` in addition to the inherited environment

#### Scenario: Cleared environment exposes only given variables

- **WHEN** a command's env setting is `clear([("A", "1")])`
- **THEN** the child process environment contains `A=1` and does not contain inherited variables

### Requirement: Working directory configuration

The library SHALL allow setting the child's working directory via `with_cwd`. When set, the child SHALL start in that directory; when unset, the child SHALL inherit the parent's working directory.

#### Scenario: Child runs in the configured directory

- **WHEN** `Command::make("pwd").with_cwd("/tmp")` runs via `output`
- **THEN** the captured stdout is `/tmp\n`

### Requirement: Spawning entry points

The library SHALL provide three execution entry points on `Command`, all returning `IOFail`:
- `spawn` SHALL start the process and return a `Child` without waiting.
- `status` SHALL start the process, wait for it to finish, reap it, and return its `ExitStatus`.
- `output` SHALL start the process with stdout and stderr captured, wait for completion, reap it, and return an `Output` containing the `ExitStatus` and the collected `stdout`/`stderr` bytes.

A spawn failure (e.g. program not found) SHALL surface as an `IOFail` error rather than a successful `Child`.

#### Scenario: Output captures stdout

- **WHEN** `Command::make("echo").with_arg("hello").output` runs
- **THEN** it returns an `Output` whose `stdout` decodes to `"hello\n"` and whose `status.is_success` is true

#### Scenario: Status returns non-zero exit code

- **WHEN** `Command::make("false").status` runs
- **THEN** the returned `ExitStatus.code` is `some(1)`

#### Scenario: Status returns arbitrary exit code

- **WHEN** `Command::make("sh").with_args(["-c", "exit 42"]).status` runs
- **THEN** the returned `ExitStatus.code` is `some(42)`

#### Scenario: Spawning a missing program fails

- **WHEN** `spawn` is called for a non-existent program
- **THEN** the result is an `IOFail` error, not a `Child`
