#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
cc -std=gnu11 -g -O1 -fsanitize=address,undefined -Wno-deprecated-declarations \
   -c components/cjson/cJSON.c -o "$out/json.o"
cc -std=gnu11 -g -O1 -fsanitize=address,undefined \
   -Icomponents/app_capture -Icomponents/app_metrics/include -Icomponents/cjson \
   tests/motion.c components/app_capture/edge.c components/app_metrics/toolmap.c \
   "$out/json.o" -lm -o "$out/motion"
if [ "$#" -eq 1 ]; then
  mkdir "$out/probe"
  cp "$1" "$out/probe/00000009.wmj"
  "$out/motion" "$out/check" "$out/probe"
else
  "$out/motion" "$out/check"
fi
