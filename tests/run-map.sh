#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
g=managed_components/espressif__esp-gsp
for t in toolmap cloud; do
  cc -std=c11 -g -fsanitize=address,undefined -Icomponents/app_metrics/include \
    -I"$g/tools/sim_bridge/include" -I"$g/include" \
    '-DWM_DEMO_FILE="components/app_dashboard/demo.bin"' \
    tests/"$t".c components/app_metrics/toolmap.c components/app_metrics/history.c -lm -o "$out/$t"
  "$out/$t"
done
