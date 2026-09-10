#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PORT="${1:-}"

if [[ -z "${PORT}" ]]; then
    echo "用法: $0 /dev/cu.usbmodemXXXX" >&2
    echo "可用串口:" >&2
    ls /dev/cu.usb* 2>/dev/null || true
    exit 2
fi

if [[ ! -e "${PORT}" ]]; then
    echo "错误: 串口不存在: ${PORT}" >&2
    exit 2
fi

cd "${PROJECT_DIR}"
echo "开始烧录并打开串口监视器..."
# IDF_PATH / python venv selection / PATH hygiene live in the repo-root
# scripts/_idf_env.sh, shared with papillon_nest and build_v6_0_2.sh so the
# toolchain bootstrap has exactly one definition.
source "${PROJECT_DIR}/../scripts/_idf_env.sh"
idf.py -B build_v6_0_2 -p "${PORT}" flash