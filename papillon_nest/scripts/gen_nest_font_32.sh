#!/usr/bin/env bash
#
# PAPILLON Nest — 生成 32px 大号中文字库（仅限 24 节气字集）
#
# 用途：第 3 页中心节气名。nest_font_16 是唯一的通用中文字库但只有 16px，
# 在 360px 圆屏上居中显示两个汉字太小、读不出"现在到哪个节气"。
#
# 只收 24 节气用到的 30 个字（scripts/nest_font_32_symbols.txt），而不是
# 16px 字库那 3763 字：32px 4bpp 下每字约 512 字节，全字集要 1.9 MB flash，
# 节气字集只要约 15 KB。
#
# main/assets/nest_font_32.c 是生成物。AGENTS.md 硬规则：不得手改字节数组，
# 需要改字集就改 scripts/nest_font_32_symbols.txt 然后重跑本脚本。
#
# 用法
#   bash scripts/gen_nest_font_32.sh                 # 生成到 main/assets/nest_font_32.c
#   bash scripts/gen_nest_font_32.sh /tmp/out.c      # 生成到指定文件
#
# 前置
#   npm install lv_font_conv@1.5.3       # 版本需固定，换版本会整体改变输出
#   如需指定可执行文件位置：LV_FONT_CONV=/path/to/lv_font_conv bash scripts/...
#
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

SYMBOLS_FILE="scripts/nest_font_32_symbols.txt"
FONT_FILE="managed_components/lvgl__lvgl/demos/multilang/assets/fonts/NotoSansSC-Medium.otf"
OUT="${1:-main/assets/nest_font_32.c}"

LV_FONT_CONV="${LV_FONT_CONV:-$HOME/.workbuddy/binaries/node/workspace/node_modules/.bin/lv_font_conv}"

if [[ ! -f "$SYMBOLS_FILE" ]]; then
    echo "缺少字集文件：$SYMBOLS_FILE" >&2
    exit 1
fi
if [[ ! -f "$FONT_FILE" ]]; then
    echo "缺少源字体：$FONT_FILE" >&2
    echo "（它随 lvgl 组件一起落在 managed_components/，重新拉取组件后才会出现）" >&2
    exit 1
fi
if ! command -v "$LV_FONT_CONV" >/dev/null 2>&1; then
    echo "找不到 lv_font_conv：$LV_FONT_CONV" >&2
    echo "安装：npm install lv_font_conv@1.5.3  或用 LV_FONT_CONV=<路径> 指定" >&2
    exit 1
fi

SYMBOLS="$(sed 's/^#.*$//' "$SYMBOLS_FILE" | tr -d '\r\n')"

echo "字集字符数：${#SYMBOLS}"
echo "输出：$OUT"

"$LV_FONT_CONV" \
    --font "$FONT_FILE" \
    --size 32 \
    --bpp 4 \
    --format lvgl \
    -r 0x20-0x7E \
    --symbols "$SYMBOLS" \
    --lv-include lvgl.h \
    --lv-font-name nest_font_32 \
    -o "$OUT"

# --lv-include lvgl.h 不能省。省略时生成文件的 #else 分支是 "lvgl/lvgl.h"，
# 而本工程没有定义 LV_LVGL_H_INCLUDE_SIMPLE，会走到那个分支并编译失败。

echo "生成完毕：$(wc -c < "$OUT") 字节"
