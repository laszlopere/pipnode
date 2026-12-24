#!/usr/bin/env bash
#
# Compile and run all pipnode C unit tests (tests/unit/test-*.c).
#
# These are the headless, in-process node tests: they never use the
# network or open a GUI, and write temporary files only, so this is safe
# to run on a server.  The separate Python functional tests under tests/ — which
# drive the GTK editor over D-Bus and need a display — are NOT run here.
#
# They run twice: in the "C" locale, and with the numbers of a locale that
# has a decimal comma, if this machine has one.
#
# Usage:
#   ./run-unit-tests.sh [-v|--verbose]
#
#   -v, --verbose   pass --verbose to each test for the per-check breakdown
#   -h, --help      show this help
#
# Exit status is non-zero if any test fails.

set -euo pipefail

verbose=0
case "${1:-}" in
    -v|--verbose) verbose=1 ;;
    -h|--help)
        sed -n '3,20p' "$0" | sed 's/^# \{0,1\}//'
        exit 0
        ;;
    "") ;;
    *)  echo "$0: unknown option '$1' (try --help)" >&2; exit 2 ;;
esac

# Always operate from the repository root (the directory holding this
# script), so the script works regardless of the caller's CWD.
root="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$root"

# --- Bootstrap the build system on a fresh checkout -------------------
# The generated autotools files are not tracked, so regenerate them the
# first time (or after configure.ac / a Makefile.am changes adds the
# tests/unit subdir).
if [ ! -x ./configure ]; then
    echo ">> autoreconf -i"
    autoreconf -i
fi
if [ ! -f tests/unit/Makefile ]; then
    echo ">> ./configure"
    ./configure
fi

# --- Compile: the libraries first, then the unit-test programs --------
# panel-widgets comes before lib: libpipnode-gui embeds its library.
# `check TESTS=` builds every check_PROGRAM listed in the Makefile but
# runs none of them, so we drive the runs ourselves below (which lets us
# stream --verbose output and tally the result).
echo ">> building libpipnode and unit tests"
build_log="$(mktemp)"
trap 'rm -f "$build_log"' EXIT
if ! { make -C panel-widgets && make -C lib && make -C tests/unit check TESTS=; } >"$build_log" 2>&1; then
    echo "!! build failed:" >&2
    cat "$build_log" >&2
    exit 1
fi

# --- Run every discovered test program -------------------------------
pass=0
fail=0
failed=()
shopt -s nullglob
echo ">> running unit tests"
echo "------------------------------------------------------------"
for src in tests/unit/test-*.c; do
    base="$(basename "$src" .c)"
    args=()
    [ "$verbose" -eq 1 ] && args=(--verbose)
    # Run from tests/unit so the libtool wrapper resolves libpipnode.
    if ( cd tests/unit && ./"$base" "${args[@]}" ); then
        pass=$((pass + 1))
    else
        fail=$((fail + 1))
        failed+=("$base")
    fi
    echo
done
echo "------------------------------------------------------------"

if [ "$((pass + fail))" -eq 0 ]; then
    echo "no unit tests found under tests/unit/"
    exit 1
fi

# --- Run them again with a decimal comma ------------------------------
# The first run listed the test cases already, so this one prints the
# output of the programs that fail only (with --verbose, of all).  They
# run side by side, each with its output in a file.
comma_locale=""
for name in $(locale -a 2>/dev/null); do
    if [ "$(LC_ALL="$name" locale decimal_point 2>/dev/null)" = "," ]; then
        comma_locale="$name"
        break
    fi
done

comma_pass=0
comma_failed=()
if [ -n "$comma_locale" ]; then
    echo ">> running unit tests with a decimal comma ($comma_locale)"
    log_dir="$(mktemp -d)"
    trap 'rm -rf "$build_log" "$log_dir"' EXIT
    # shellcheck disable=SC2016  # $1 and $2 are those of the inner shell
    ( cd tests/unit && printf '%s\n' test-*.c | sed 's/\.c$//' |
        PIPNODE_TEST_LC_NUMERIC="$comma_locale" \
        xargs -P "$(nproc)" -I{} sh -c \
            './"$1" --verbose >"$2/$1.log" 2>&1 && : >"$2/$1.ok" || :' \
            sh {} "$log_dir" )
    for src in tests/unit/test-*.c; do
        base="$(basename "$src" .c)"
        if [ -e "$log_dir/$base.ok" ]; then
            comma_pass=$((comma_pass + 1))
            [ "$verbose" -eq 0 ] || cat "$log_dir/$base.log"
        else
            comma_failed+=("$base")
            cat "$log_dir/$base.log"
        fi
    done
    echo "------------------------------------------------------------"
fi

status=0
echo "unit tests: $pass passed, $fail failed"
if [ "$fail" -gt 0 ]; then
    printf 'failed: %s\n' "${failed[*]}"
    status=1
fi
if [ -z "$comma_locale" ]; then
    echo "with a decimal comma: not run, no such locale here (see locale -a)"
else
    echo "with a decimal comma: $comma_pass passed, ${#comma_failed[@]} failed"
    if [ "${#comma_failed[@]}" -gt 0 ]; then
        printf 'failed: %s\n' "${comma_failed[*]}"
        status=1
    fi
fi
exit "$status"
