#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cc -std=gnu11 -O1 -g -fsanitize=address,undefined -Icomponents/app_metrics/include tests/history.c -o "$out/check"
"$out/check" "$out/empty" "$@"
cc -std=gnu11 -O1 -g -fsanitize=address,undefined -Icomponents/app_metrics/include tests/manual.c -o "$out/manual"
"$out/manual" "$out/multi"
cc -std=gnu11 -O1 -g -fsanitize=address,undefined -Icomponents/app_metrics/include tests/management.c -o "$out/management"
"$out/management" "$out/library"
