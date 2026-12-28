#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d "${TMPDIR:-/tmp}/console-tests.XXXXXX")
trap 'rm -f "$out"/test_*; rmdir "$out"' EXIT
count=0
for test in tests/test_*.c; do
    name=$(basename "$test" .c)
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:-} -Imain -Itests/stubs "$test" \
        main/amaran_profile.c main/amaran_telink.c main/fixture_identity.c \
        main/godox.c main/nanlite.c -o "$out/$name"
    "$out/$name"
    count=$((count + 1))
done
echo "$count host test executables passed"
