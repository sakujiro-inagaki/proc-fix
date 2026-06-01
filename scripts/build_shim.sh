#!/bin/sh
# Compile the C shim for proc-fix.
#
# Invoked via fixproj.toml's `preliminary_commands`. proc-fix depends
# only on libc (posix_spawn, waitpid, kill, sigaction, fdopen), so there
# is no pkg-config step and nothing is echoed through the `fix.ld_flags=`
# channel — libc is linked by default.
#
# The output object path (build/proc_shim.o) must match `[build] objects`
# in fixproj.toml.
set -eu

CC="${CC:-cc}"

mkdir -p build

# shellcheck disable=SC2086
$CC -Wall -Wextra -Werror -O2 -fPIC \
    -c -o build/proc_shim.o c_src/proc_shim.c
