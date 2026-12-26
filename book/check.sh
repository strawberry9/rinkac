#!/usr/bin/env bash
# Checks the book against the compiler: every program under examples/ does
# what the book says it does.
#
#   ./check.sh                 # uses ../build/rinkac and ../build/rinkafmt
#   RINKAC=... ./check.sh
#   ./check.sh --regenerate    # rewrite the .out and .err files (read the diff!)
#
# examples/chNN/NAME.rkc is a program of chapter NN, examples/apX/NAME.rkc one
# of appendix X. Beside it stands one of
#   NAME.out   what it prints when it runs, standard output and error together
#   NAME.err   what `rinkac --check` says about it: a program that shows a
#              mistake, which does not compile
# and it may have
#   NAME.in    its standard input; otherwise that is empty
#   NAME.args  its arguments, on one line
#   NAME.opts  options for the compiler, such as --unittest
#   NAME/      the files of its other modules
# Then every program, output and message has to stand in a chapter under src/
# word for word (embedded.py), and every program that runs is laid out as
# rinkafmt would do it.
set -u
here="$(cd "$(dirname "$0")" && pwd)"
RINKAC="${RINKAC:-$here/../build/rinkac}"
RINKAFMT="${RINKAFMT:-$here/../build/rinkafmt}"
regenerate=0
[ "${1:-}" = "--regenerate" ] && regenerate=1
fail=0
count=0

# What the program NAME.rkc in the current directory prints or is told.
result() {
    local name="$1" args="" opts=""
    [ -f "$name.opts" ] && opts="$(cat "$name.opts")"
    if [ -f "$name.err" ] || { [ $regenerate = 1 ] && [ ! -f "$name.out" ]; }; then
        "$RINKAC" --check "$name.rkc" 2>&1
        return
    fi
    [ -f "$name.args" ] && args="$(cat "$name.args")"
    if [ -f "$name.in" ]; then
        timeout 60 "$RINKAC" $opts --run "$name.rkc" $args <"$name.in" 2>&1
    else
        timeout 60 "$RINKAC" $opts --run "$name.rkc" $args </dev/null 2>&1
    fi
}

for f in "$here"/examples/*/*.rkc; do
    dir="$(dirname "$f")"; name="$(basename "$f" .rkc)"
    expected="$dir/$name.out"
    [ -f "$dir/$name.err" ] && expected="$dir/$name.err"
    # whether a crash leaves a core file depends on the machine
    got="$(cd "$dir" && result "$name" | sed 's/ (core dumped)$//')"
    count=$((count + 1))
    if [ $regenerate = 1 ]; then
        printf '%s\n' "$got" >"$expected"
    elif [ ! -f "$expected" ]; then
        echo "FAIL ${f#$here/}: neither .out nor .err"; fail=$((fail + 1))
    elif [ "$got" != "$(cat "$expected")" ]; then
        echo "FAIL ${f#$here/}"; diff <(cat "$expected") <(printf '%s\n' "$got") | head -n 12
        fail=$((fail + 1))
    fi
done
[ $regenerate = 1 ] && { echo "book: wrote the results of $count programs"; exit 0; }

if command -v python3 >/dev/null; then
    python3 -I "$here/embedded.py" "$here" || fail=$((fail + 1))
else
    echo "book: without python3, the chapters are not compared with the files"
fi
# The programs that show a mistake are left out: some of their mistakes are
# in the layout, and rinkafmt does not touch those.
for f in "$here"/examples/*/*.out; do
    "$RINKAFMT" --check "${f%.out}.rkc" >/dev/null 2>&1 || { echo "FAIL rinkafmt would change ${f%.out}.rkc"; fail=$((fail + 1)); }
    [ -d "${f%.out}" ] && { "$RINKAFMT" --check "${f%.out}" >/dev/null 2>&1 || { echo "FAIL rinkafmt would change ${f%.out}/"; fail=$((fail + 1)); }; }
done
echo "book: $count programs, $fail problems"
[ $fail = 0 ]
