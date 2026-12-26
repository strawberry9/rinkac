#!/bin/bash
# Run every showcase, optimized and with -O0, and compare what it prints with
# the NAME.out beside it, whose last line is the exit status.
#
#     ./run_all.sh                 all of them
#     ./run_all.sh --regenerate    write the .out files instead
#
# NAME is NAME.rkc or NAME/main.rkc.  A NAME.in is its standard input.
# Environment: RINKAC, the compiler.
here=$(cd "$(dirname "$0")" && pwd)
RINKAC=$(realpath "${RINKAC:-$here/../build/rinkac}")
[ -x "$RINKAC" ] || { echo "no compiler: $RINKAC" >&2; exit 2; }
cd "$here" || exit 2

run() { # name, options
    local name=$1 file=$1.rkc input=/dev/null; shift
    [ -d "$name" ] && file=$name/main.rkc
    [ -f "$name.in" ] && input=$name.in
    timeout -k 2 20 "$RINKAC" "$@" --run "$file" <"$input" 2>&1
    echo "[exit $?]"
}

passed=0 failed=0
for f in *.rkc */main.rkc; do
    name=${f%/main.rkc}; name=${name%.rkc}
    if [ "$1" = --regenerate ]; then
        run "$name" >"$name.out"
        echo "wrote $name.out"
        continue
    fi
    for options in "" -O0; do
        if run "$name" $options | diff "$name.out" - >&2; then
            passed=$((passed + 1))
        else
            echo "FAIL $name $options"; failed=$((failed + 1))
        fi
    done
done
[ "$1" = --regenerate ] && exit 0
# and the unittest blocks of those that have some
for f in $(grep -l '^unittest' *.rkc */*.rkc | grep -Ev '^(merryxmas|happynewyear)/' |
           sed 's:/.*:/main.rkc:' | sort -u); do
    if timeout -k 2 20 "$RINKAC" --unittest --run "$f" >/dev/null; then
        passed=$((passed + 1))
    else
        echo "FAIL $f --unittest"; failed=$((failed + 1))
    fi
done
# Those in merryxmas and happynewyear draw with a graphics card, which a test
# cannot count on.
# Their unittest blocks need none, only SDL2's and OpenGL's libraries to
# link with: where these are missing, the programs are only checked.
libs=/usr/lib/x86_64-linux-gnu
for f in merryxmas/*.rkc happynewyear/*.rkc; do
    if [ -e $libs/libSDL2-2.0.so.0 ] && [ -e $libs/libGL.so.1 ] &&
       command -v ld >/dev/null; then
        set -- -glibc -l:libSDL2-2.0.so.0 -l:libGL.so.1 --unittest --run
    else
        set -- --check
    fi
    if timeout -k 2 120 "$RINKAC" "$@" "$f" >/dev/null; then
        passed=$((passed + 1))
    else
        echo "FAIL $f $*"; failed=$((failed + 1))
    fi
done
echo "showcase: $passed passed, $failed failed"
[ $failed = 0 ]
