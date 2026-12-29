#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d "${TMPDIR:-/tmp}/console-tests.XXXXXX")
trap 'rm -f "$out"/test_* "$out"/*.o; rmdir "$out"' EXIT

compile() {
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror ${CFLAGS:-} -Imain -Itests/stubs "$@"
}

# All test executables use the same flags. Compile shared protocol sources once.
for src in main/amaran_profile.c main/amaran_telink.c main/fixture_fx.c main/fixture_identity.c main/godox.c main/nanlite.c; do
    compile -c "$src" -o "$out/$(basename "$src" .c).o"
done
count=0
for test in tests/test_*.c; do
    name=$(basename "$test" .c)
    compile "$test" "$out"/*.o -o "$out/$name"
    "$out/$name"
    count=$((count + 1))
done
echo "$count host test executables passed"
