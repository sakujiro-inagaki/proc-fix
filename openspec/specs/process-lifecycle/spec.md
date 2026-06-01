# process-lifecycle Specification

## Purpose

Managing a spawned `Child`: accessing its PID and piped stdio handles, waiting for termination (blocking, non-blocking, and timed), sending signals, graceful shutdown, zombie reaping, and exit-status representation.

## Requirements

### Requirement: Child handle and PID

The library SHALL provide a `Child` type representing a spawned process, exposing its `pid`. For streams configured as `pipe`, the corresponding parent-side `IOHandle` SHALL be available on the `Child`; for non-pipe streams the handle SHALL be absent.

#### Scenario: PID is accessible

- **WHEN** a process is spawned
- **THEN** `Child::pid` returns its positive process id

#### Scenario: Pipe handle present only for pipe streams

- **WHEN** a command with `with_stdin(Stdio::pipe())` and default stdout/stderr is spawned
- **THEN** the child's stdin handle is `some` and its stdout/stderr handles are `none`

### Requirement: Stdio handle extraction with ownership transfer

The library SHALL provide `take_stdin`, `take_stdout`, and `take_stderr`, each returning a tuple of the optional `IOHandle` and the updated `Child`. Each handle SHALL be extractable at most once: a second take of the same stream SHALL return `none`. This models ownership transfer of the handle out of the `Child`.

#### Scenario: First take yields the handle

- **WHEN** `take_stdout` is called on a child whose stdout is piped
- **THEN** the returned option is `some(handle)` and the returned child no longer holds a stdout handle

#### Scenario: Second take yields none

- **WHEN** `take_stdout` is called twice on the same stream
- **THEN** the second call returns `none`

### Requirement: Blocking wait

The library SHALL provide `Child::wait`, which blocks until the process terminates, reaps it via `waitpid`, and returns its `ExitStatus`.

#### Scenario: Wait returns the exit status

- **WHEN** a short-lived process is spawned and `wait` is called
- **THEN** `wait` returns its `ExitStatus` and the process is reaped (no zombie remains)

### Requirement: Non-blocking wait

The library SHALL provide `Child::try_wait`, returning a tuple of an optional `ExitStatus` and the updated `Child`. If the process is still running, the option SHALL be `none`; if it has terminated, the process SHALL be reaped and the option SHALL be `some(status)`.

#### Scenario: Still-running process reports none

- **WHEN** `try_wait` is called on a process that is still running
- **THEN** the returned option is `none`

#### Scenario: Finished process reports status and is reaped

- **WHEN** `try_wait` is called after the process has exited
- **THEN** the returned option is `some(status)` and the process is reaped

### Requirement: Timed wait

The library SHALL provide `Child::wait_timeout(ms)`, returning a tuple of an optional `ExitStatus` and the updated `Child`. If the process terminates within the timeout it SHALL be reaped and `some(status)` returned; if the timeout elapses first, `none` SHALL be returned and the process left running.

#### Scenario: Timeout elapses for long-running process

- **WHEN** `Command::make("sleep").with_arg("10").spawn` is followed by `wait_timeout(100)`
- **THEN** the returned option is `none` and the process is still running

#### Scenario: Process finishes before timeout

- **WHEN** a process that exits quickly is awaited with a generous timeout
- **THEN** the returned option is `some(status)` and the process is reaped

### Requirement: Signal sending

The library SHALL provide signal-sending operations on `Child`: `kill` (SIGKILL), `terminate` (SIGTERM), and `signal(sig)` (an arbitrary signal number). Each SHALL deliver the signal to the child process and return `IOFail ()`.

#### Scenario: Kill terminates a running process

- **WHEN** a long-running process is sent `kill` and then `wait` is called
- **THEN** `wait` reaps it and returns a `signaled` status for SIGKILL

#### Scenario: Arbitrary signal delivery

- **WHEN** `signal(Proc.Signal::sigterm)` is sent to a child
- **THEN** the child receives SIGTERM

### Requirement: Graceful shutdown

The library SHALL provide `Child::shutdown(timeout_ms)`, which first sends SIGTERM, waits up to `timeout_ms` for the process to exit, and—if it has not exited—sends SIGKILL and waits for it to be reaped. It SHALL return the final `ExitStatus`.

#### Scenario: Process exits on SIGTERM

- **WHEN** `shutdown` targets a process that exits promptly on SIGTERM
- **THEN** it returns a `signaled` status for SIGTERM (or the process's clean exit status) without resorting to SIGKILL

#### Scenario: Stubborn process is force-killed

- **WHEN** `shutdown` targets a process that ignores SIGTERM, with a short timeout
- **THEN** after the timeout SIGKILL is sent and the returned status reflects SIGKILL

### Requirement: Zombie reaping guarantee

Every code path that observes a child's termination (`wait`, `try_wait`, `wait_timeout`, `status`, `output`, `shutdown`) SHALL reap the process via `waitpid` so that no zombie process remains.

#### Scenario: No zombie after kill-then-wait

- **WHEN** a process is killed and subsequently awaited
- **THEN** the process is reaped and does not remain as a zombie

### Requirement: Exit status representation

The library SHALL provide an `ExitStatus` type with variants `exited(code)`, `signaled(signal_number, core_dumped)`, `stopped(signal_number)`, and `unknown(raw)`, derived from the raw `waitpid` status. It SHALL provide: `is_success` (true only for `exited(0)`), `code` (`some(code)` for `exited`, `none` otherwise), and `to_string` (human-readable, e.g. `"exit code 0"`, `"killed by SIGTERM"`).

#### Scenario: Success detection

- **WHEN** the status is `exited(0)`
- **THEN** `is_success` is true and `code` is `some(0)`

#### Scenario: Non-zero exit is not success

- **WHEN** the status is `exited(1)`
- **THEN** `is_success` is false and `code` is `some(1)`

#### Scenario: Signaled status has no exit code

- **WHEN** the status is `signaled(15, false)`
- **THEN** `code` is `none`, `is_success` is false, and `to_string` mentions SIGTERM
