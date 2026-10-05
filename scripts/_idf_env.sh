#!/usr/bin/env bash
# PapillonLumi/scripts/_idf_env.sh — shared ESP-IDF environment bootstrap
#
# Lives at the repository root because BOTH firmware projects
# (papillon_nest on ESP32-S3, papillon_wing on ESP32-C3) build against the
# same ESP-IDF v6.0.2. One copy, sourced by:
#   papillon_nest/scripts/build_v6_0_2.sh
#   papillon_wing/scripts/build_v6_0_2.sh
#   papillon_wing/scripts/flash_v6_0_2.sh
#
# MUST be sourced (never executed). Assumes the caller already runs under
# `set -euo pipefail`. Callers reach it via ${PROJECT_DIR}/../scripts/ and must
# set PROJECT_DIR first (it is used to decide the component-manager switch).
#
# WHY THIS FILE EXISTS
# --------------------
# 1. export.sh picks the first `python3` it finds on PATH and derives the venv
#    directory name from that interpreter's version:
#        ${IDF_TOOLS_PATH}/python_env/idf<idf_ver>_py<py_major.py_minor>_env
#    Tool launchers (WorkBuddy, VS Code, IDE terminals) like to prepend their
#    own managed Python 3.13 shim, so IDF goes looking for
#    "idf6.0_py3.13_env", finds nothing, and the build dies before it starts.
#
#    Fix: locate the venv that ACTUALLY exists for this IDF version and pin
#    IDF_PYTHON_ENV_PATH to it. tools/activate.py honours that variable
#    (idf_tools.get_python_env_path: `os.getenv('IDF_PYTHON_ENV_PATH') or ...`)
#    and skips its own version probing entirely — so the ambient python3 no
#    longer matters at all.
#
# 2. The same shim injects sitecustomize via PYTHONPATH, which makes idf.py's
#    os.mkdir(build/log) FileExistsError get misreported as PermissionError and
#    crashes the build. Dropping PYTHONPATH lets idf.py's own
#    `except FileExistsError: pass` work normally.
#
# Both projects used to carry ad-hoc copies of this logic (papillon_nest even
# pinned a stale venv at ~/.espressif/tools/python/v6.0.2/venv — an IDF 4.x-era
# layout that a future `idf_tools.py uninstall` will happily delete). It now
# lives here so there is exactly one place to fix when the toolchain moves.

# IDF_PATH and IDF_TOOLS_PATH are both hard-coded rather than `${VAR:-default}`,
# for the same reason: an inherited value silently moves the ground under the
# build. An inherited IDF_PATH pointing at e.g. v5.5 compiles against the wrong
# SDK; an inherited IDF_TOOLS_PATH moves the venv.
#
# That second one is not hypothetical. The ESP-IDF Installation Manager drops
# ~/.espressif/tools/activate_idf_v6.0.2.sh, which exports
#     IDF_TOOLS_PATH=~/.espressif/tools
#     IDF_PYTHON_ENV_PATH=~/.espressif/tools/python/v6.0.2/venv   (!)
# Source it - or let an IDE source it for you - and export.sh goes looking for
# ~/.espressif/tools/python_env/idf6.0_py3.14_env, which has never existed here,
# and dies naming that path. On this machine the real venvs live in
# ~/.espressif/python_env/. Trusting the environment is what breaks it, so do
# not: the version this repo builds against is not negotiable, and ${HOME} is.
export IDF_PATH="/Users/huhonglin/.espressif/v6.0.2/esp-idf"
export IDF_TOOLS_PATH="${HOME}/.espressif"
export IDF_PYTHON_CHECK_CONSTRAINTS=0

# Component manager: enable it only for projects that actually use managed
# components. papillon_nest pulls lvgl from the registry (main/idf_component.yml
# + managed_components/lvgl__lvgl + dependencies.lock); with the manager off,
# CMake dies with "Failed to resolve component 'lvgl': unknown name".
# papillon_wing has neither, so keep it off there to skip the registry
# round-trip and keep the build fully offline.
# Requires the caller to have set PROJECT_DIR before sourcing this file.
IDF_COMPONENT_MANAGER=0
if [[ -n "${PROJECT_DIR:-}" ]] &&
   { [[ -d "${PROJECT_DIR}/managed_components" ]] ||
     [[ -f "${PROJECT_DIR}/main/idf_component.yml" ]]; }; then
    IDF_COMPONENT_MANAGER=1
fi
export IDF_COMPONENT_MANAGER

# Drop the host tool's python shims: they hijack version detection (1) and
# inject sitecustomize that breaks idf.py (2). IDF_PYTHON_ENV_PATH is cleared
# first so a stale/inherited value cannot override the pinning below.
unset PYTHONPATH PYTHONSTARTUP PYTHONHOME
unset IDF_PYTHON_ENV_PATH

# Read <major>.<minor> straight from the IDF tree, so the venv prefix tracks
# the toolchain instead of being a second hard-coded constant.
# Single awk pass: grep -oE with an end anchor is unreliable on BSD grep, and
# piping grep into grep trips pipefail when -m1 closes the upstream early.
_idf_env_version_tag() {
    local version_cmake="${IDF_PATH}/tools/cmake/version.cmake"
    [[ -f "${version_cmake}" ]] || return 1
    local tag
    tag=$(awk '
        /IDF_VERSION_MAJOR/ { n = $0; gsub(/[^0-9]/, "", n); if (n != "") maj = n }
        /IDF_VERSION_MINOR/ { n = $0; gsub(/[^0-9]/, "", n); if (n != "") min = n }
        END { if (maj != "" && min != "") printf "%s.%s", maj, min }
    ' "${version_cmake}" 2>/dev/null || true)
    [[ -n "${tag}" ]] || return 1
    printf '%s' "${tag}"
}

# Echo the venv path for a given IDF tag, or fail. Unmatched globs stay literal
# under the default (nullglob off) and fail the -x test, so no nullglob needed.
_idf_env_pick_venv() {
    local tag="$1" candidate
    for candidate in "${IDF_TOOLS_PATH}"/python_env/idf"${tag}"_py3.*_env; do
        if [[ -x "${candidate}/bin/python" ]]; then
            printf '%s' "${candidate}"
            return 0
        fi
    done
    return 1
}

IDF_PY_ENV=""
if IDF_ENV_TAG=$(_idf_env_version_tag); then
    IDF_PY_ENV=$(_idf_env_pick_venv "${IDF_ENV_TAG}" || true)
fi

if [[ -n "${IDF_PY_ENV}" ]]; then
    # Pin the venv: this is what actually stops export.sh from probing python.
    export IDF_PYTHON_ENV_PATH="${IDF_PY_ENV}"
    # Also put it first on PATH so that, even if something bypasses the pin,
    # `python3` resolves to the same interpreter the venv was built with.
    PATH="${IDF_PY_ENV}/bin:${PATH}"
    export PATH
    echo "idf python venv: ${IDF_PY_ENV}"
else
    echo "warning: no IDF python venv found under ${IDF_TOOLS_PATH}/python_env" \
         "for IDF ${IDF_ENV_TAG:-?}; falling back to export.sh's python probe." >&2
    echo "         If the build fails on a missing venv, run:" >&2
    echo "         ${IDF_PATH}/install.sh" >&2
fi

# shellcheck source=/dev/null
source "${IDF_PATH}/export.sh"
