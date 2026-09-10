#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export CCACHE_DIR="${PROJECT_DIR}/.ccache"

# IDF_PATH / python venv selection / PATH hygiene live in the repo-root
# scripts/_idf_env.sh, shared with papillon-wing so the toolchain bootstrap has
# exactly one definition. Two things it fixes vs. the old inline block:
#   1. the previous IDF_PYTHON_ENV_PATH pointed at the IDF 4.x-era
#      ~/.espressif/tools/python/v6.0.2/venv, which `idf_tools.py uninstall`
#      treats as an outdated tool and will delete;
#   2. it drops the IDE's PYTHONPATH shim, which otherwise re-raises idf.py's
#      os.mkdir(build/log) FileExistsError as PermissionError and kills every
#      incremental build that already has a build/log.
source "${PROJECT_DIR}/../scripts/_idf_env.sh"

cd "${PROJECT_DIR}"
idf.py build
