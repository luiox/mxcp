#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Copyright 2026 luiox
set -euo pipefail
cd "$(dirname "$0")/.."
out=build/host-clang
mkdir -p "$out"
flags=(-pedantic-errors -Wall -Wextra -Werror -O1 -g -fno-omit-frame-pointer
       -fsanitize=address,undefined -fno-sanitize-recover=all -Isrc -Iport -Itests)
queued=(-DMXCP_ENABLE_MASTER_BLOCK_MODE=1 -DMXCP_ENABLE_DISPATCH=1
        -DMXCP_CMD_TIMEOUT_MS=50 -DMXCP_BLOCK_TIMEOUT_MS=10)

clang -std=c99 "${flags[@]}" src/mxcp/*.c tests/*.c -o "$out/default"
"$out/default"

# C++ 线程压测和协议测试共用同一组 C99 对象，避免用 C++ 前端编译协议栈。
objects=()
for src in src/mxcp/*.c; do
    obj="$out/$(basename "$src" .c).o"
    clang -std=c99 "${flags[@]}" "${queued[@]}" -c "$src" -o "$obj"
    objects+=("$obj")
done
clang -std=c99 "${flags[@]}" "${queued[@]}" "${objects[@]}" tests/*.c -o "$out/queued"
"$out/queued"
clang++ -std=c++17 -pthread "${flags[@]}" "${queued[@]}" "${objects[@]}" tests/stress_dispatch.cpp -o "$out/stress"
"$out/stress"

clang -std=c99 "${flags[@]}" -Iexamples/e3119 '-DMXCP_USER_CONFIG="e3119_config.h"' \
    src/mxcp/*.c examples/e3119/e3119_xcp.c tests/e3119/test_e3119.c -o "$out/board"
"$out/board"
"$out/board" --trace > "$out/trace.csv"
python3 -B -m unittest discover -s tests/e3119 -p 'test_*.py'
python3 -B tools/e3119_trace.py "$out/trace.csv" --max-jitter-us 0 --min-samples 128 --max-bus-gap-us 1000
