#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cc -std=gnu11 -g -O1 -fsanitize=address,undefined -Wno-deprecated-declarations -c components/cjson/cJSON.c -o "$out/json.o"
cc -std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Icomponents/app_capture -Icomponents/app_metrics/include -Icomponents/cjson \
  tests/discovery.c components/app_capture/discovery.c components/app_capture/edge.c \
  "$out/json.o" -lm -o "$out/check"
"$out/check"
cc -std=gnu11 -g -O1 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Itests/stub -Icomponents/app_capture -Icomponents/app_metrics/include \
  tests/preferences.c components/app_capture/preferences.c -o "$out/prefs"
"$out/prefs"
