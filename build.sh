#!/bin/bash
# build.sh test      run every test, in a checked build and in a release build
# build.sh mutants   plant bugs and make sure the tests catch each one
# build.sh soak      random tests with new seeds until stopped
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p bin

FLAGS="-std=c17 -g -Wall -Wextra -Werror -Wshadow -Wconversion -Wno-sign-conversion -ffp-contract=off -Isrc"
CHECKED="-O1 -DSLOW_CHECKS -DSM_LOG2=1 -fsanitize=address,undefined -fno-sanitize-recover=undefined"
RELEASE="-O2 -DNDEBUG"
SRC="src/base.c src/arena.c src/slotmap.c"

case "${1:-}" in
test)
    clang $FLAGS $CHECKED $SRC test/test.c -o bin/test_checked & a=$!
    clang $FLAGS $RELEASE $SRC test/test.c -o bin/test_release & b=$!
    wait $a; wait $b
    bin/test_checked > bin/checked.log 2>&1 & a=$!
    bin/test_release > bin/release.log 2>&1 & b=$!
    bad=0
    wait $a || bad=1
    wait $b || bad=1
    echo "== checked build"; cat bin/checked.log
    echo "== release build"; cat bin/release.log
    exit $bad ;;
mutants) FLAGS="$FLAGS $CHECKED" SRC="$SRC" test/mutants.sh ;;
soak)
    clang $FLAGS $RELEASE -DSM_LOG2=1 $SRC test/test.c -o bin/soak
    exec bin/soak soak ${2:-} ;;
*) sed -n '2,4p' "$0"; exit 1 ;;
esac
