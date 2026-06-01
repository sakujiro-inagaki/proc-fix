# process-signals Specification

## Purpose

POSIX signal support for process management: signal-number constants, async-signal-safe SIGCHLD handling, SIGPIPE suppression, and signal name/number conversion helpers.

## Requirements

### Requirement: Signal constants

The library SHALL expose standard POSIX signal numbers as values: `sigterm` (15), `sigkill` (9), `sigint` (2), `sighup` (1), `sigusr1`, `sigusr2`, `sigchld`, and `sigpipe` (13). The value of `sigchld` (and any platform-variant signals) SHALL match the host platform (e.g. 17 on Linux, 20 on macOS).

#### Scenario: Common signal numbers

- **WHEN** the constants are read
- **THEN** `sigterm` is 15, `sigkill` is 9, `sigint` is 2, `sighup` is 1, and `sigpipe` is 13

#### Scenario: Platform-specific SIGCHLD

- **WHEN** `sigchld` is read on macOS
- **THEN** it is 20; on Linux it is 17

### Requirement: Async-signal-safe SIGCHLD handling

The library SHALL provide `install_sigchld_handler : IO ()` that installs a SIGCHLD handler which only sets a global flag (async-signal-safe), and `check_sigchld : IO Bool` that returns whether SIGCHLD has been delivered since the last check and clears the flag. The flag mechanism SHALL follow the same async-signal-safe pattern used for SIGWINCH in term-fix.

The library SHALL NOT automatically reap children inside the handler; reaping SHALL be driven explicitly by the caller (via `try_wait` per child) after observing the flag.

#### Scenario: Flag is raised when a child exits

- **WHEN** the SIGCHLD handler is installed and a spawned child subsequently exits
- **THEN** the next `check_sigchld` returns true

#### Scenario: Flag clears after observation

- **WHEN** `check_sigchld` returns true and is called again with no new SIGCHLD
- **THEN** the second call returns false

### Requirement: SIGPIPE suppression

The library SHALL provide `ignore_sigpipe : IO ()` that sets SIGPIPE to be ignored, so that writing to a pipe whose reader has exited yields an `EPIPE` error rather than terminating the process. This SHALL NOT be applied automatically; the caller invokes it explicitly.

#### Scenario: Writing to a closed pipe does not kill the process

- **WHEN** `ignore_sigpipe` has been called and the parent writes to a pipe whose child reader has exited
- **THEN** the parent process is not terminated by SIGPIPE (the write fails with an error instead)

### Requirement: Signal name and number conversion

The library SHALL provide `name_to_number : String -> Option I32` and `number_to_name : I32 -> String` for debugging. `name_to_number` SHALL accept names such as `"SIGTERM"` and return the matching number, and `none` for unknown names. `number_to_name` SHALL return a readable name for known signals.

#### Scenario: Known name resolves to number

- **WHEN** `name_to_number("SIGTERM")` is called
- **THEN** it returns `some(15)`

#### Scenario: Unknown name resolves to none

- **WHEN** `name_to_number("SIGNOTREAL")` is called
- **THEN** it returns `none`

#### Scenario: Number resolves to name

- **WHEN** `number_to_name(9)` is called
- **THEN** it returns a string identifying SIGKILL
