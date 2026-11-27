#!/usr/bin/env bash
# 本地编译脚本：32MB Flash / app5M 分区 / rev3.x(postv3)，出英文与中文两个变体。
# 依赖：arduino-cli + esp32 核心 3.3.12（上游指定版本，3.3.13 的 TWAI HAL 符号不兼容）。
set -euo pipefail

CLI="${ARDUINO_CLI:-arduino-cli}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${1:-$ROOT/Final-Build}"
OPTS="FlashSize=32M,PartitionScheme=app5M_fat24M_32MB,PSRAM=enabled,USBMode=hwcdc,CDCOnBoot=cdc,FlashMode=qio"
FQBN="esp32:esp32:esp32p4:ChipVariant=postv3,$OPTS"
SKETCH_NAME="$(basename "$ROOT")"

mkdir -p "$OUT"

echo "== [1/2] 英文（默认 dashboard_source.html）=="
"$CLI" compile -b "$FQBN" --build-path "$OUT/build-en" --output-dir "$OUT/firmware-en" "$ROOT"

echo "== [2/2] 中文（zh-CN/dashboard_source.zh-CN.html）=="
SKETCH=$(python3 "$ROOT/tools/prepare_chinese_build.py" \
  --project "$ROOT" --destination "$OUT/work-zh" --output-root "$OUT" | tail -1)
"$CLI" compile -b "$FQBN" --build-path "$OUT/build-zh" --output-dir "$OUT/firmware-zh" "$SKETCH"

echo
echo "产物："
ls -la "$OUT"/firmware-en/*.bin "$OUT"/firmware-zh/*.bin 2>/dev/null || true
