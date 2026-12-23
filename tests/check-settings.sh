#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cc -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
   -Icomponents/app_metrics/include -Icomponents/app_dashboard -Icomponents/app_capture \
   tests/settings.c components/app_dashboard/poll_editor.c -o "$out/check"
"$out/check"
