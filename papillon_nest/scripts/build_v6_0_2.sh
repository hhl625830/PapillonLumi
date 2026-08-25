#!/usr/bin/env bash
set -euo pipefail

export IDF_PATH="/Users/huhonglin/.espressif/v6.0.2/esp-idf"
export IDF_PYTHON_ENV_PATH="/Users/huhonglin/.espressif/tools/python/v6.0.2/venv"
export IDF_PYTHON_CHECK_CONSTRAINTS=0
export IDF_COMPONENT_MANAGER=0
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export CCACHE_DIR="${PROJECT_DIR}/.ccache"

source "${IDF_PATH}/export.sh"
cd "${PROJECT_DIR}"
idf.py build
