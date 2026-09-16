#!/usr/bin/env bash
# scripts/check_cloud_env.sh
#
# 云环境 ID 的一致性检查。真相源是仓库根目录的 cloud_env.conf ——
# 那个 ID 的消费方横跨两个 git 仓库、两种语言、两种部署单元，
# 没法共享一个文件，所以退而求其次：一处权威 + 其余全部纳入校验。
#
# 用法:
#   bash scripts/check_cloud_env.sh          # 只检查，报告差异
#   bash scripts/check_cloud_env.sh --fix    # 自动修正本地能改的
#
# --fix 能改：sdkconfig / sdkconfig.defaults / 云函数 index.js
# --fix 不能改：已构建的固件（必须重新构建才能让设备指向新环境）
#
# 漏改这个 ID 的典型症状：设备一切正常但永远收不到 OTA，因为它在轮询
# 一个不存在的云环境；或者小程序看到新版本、设备的 manifest 却是旧的。

set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CONF_FILE="${PROJECT_DIR}/cloud_env.conf"
CLOUD_FN_JS="${PROJECT_DIR}/../wechat_miniprogram/cloudfunctions/getFirmwareUrl/index.js"

SDKCONFIG="${PROJECT_DIR}/sdkconfig"
SDKCONFIG_DEFAULTS="${PROJECT_DIR}/sdkconfig.defaults"

FIX=0
for arg in "$@"; do
    case "${arg}" in
        --fix) FIX=1 ;;
        *)
            echo "unknown argument: ${arg}" >&2
            echo "usage: $0 [--fix]" >&2
            exit 2
            ;;
    esac
done

if [[ ! -f "${CONF_FILE}" ]]; then
    echo "❌ 缺少真相源: ${CONF_FILE}" >&2
    exit 1
fi
# shellcheck source=/dev/null
source "${CONF_FILE}"

EXPECTED_URL="$(papillon_ota_url)"

echo "PAPILLON 云环境一致性检查"
echo "  真相源       : cloud_env.conf"
echo "  TCB_ENV_ID   : ${TCB_ENV_ID}"
echo "  派生 OTA URL : ${EXPECTED_URL}"
echo ""

MISMATCH=0
FIXED=0

# ---- 读取器 ---------------------------------------------------------------

read_ota_url() {
    # CONFIG_PAPILLON_OTA_URL="https://..."
    [[ -f "$1" ]] || return 0
    grep -E '^CONFIG_PAPILLON_OTA_URL=' "$1" 2>/dev/null | head -1 \
        | sed -E 's/^[^"]*"([^"]*)".*$/\1/' || true
}

read_js_const() {
    # const NAME = 'value'
    [[ -f "$1" ]] || return 0
    grep -E "^const $2 = '" "$1" 2>/dev/null | head -1 \
        | sed -E "s/^const $2 = '([^']*)'.*$/\1/" || true
}

write_line() {
    # 用 | 作 sed 分隔符：值里只有 URL，不含 |，安全
    local tmp
    tmp="$(mktemp)"
    sed -E "$1" "$2" > "${tmp}"
    mv "${tmp}" "$2"
}

report() {
    # $1 = 标签  $2 = 实际值  $3 = 期望值  $4 = 修正命令（空了表示无法自动改）
    local label="$1" actual="$2" expected="$3" fixer="${4:-}"
    if [[ "${actual}" == "${expected}" ]]; then
        printf '  ✓ %-34s %s\n' "${label}" "${actual:-（未找到）}"
        return 0
    fi
    MISMATCH=$((MISMATCH + 1))
    printf '  ✗ %-34s 不一致\n' "${label}"
    printf '      现在: %s\n' "${actual:-（未找到）}"
    printf '      期望: %s\n' "${expected}"
    if [[ ${FIX} -eq 1 && -n "${fixer}" ]]; then
        eval "${fixer}"
        FIXED=$((FIXED + 1))
        printf '      → 已修正\n'
    fi
}

# ---- 逐项检查 -------------------------------------------------------------

report "sdkconfig" "$(read_ota_url "${SDKCONFIG}")" "${EXPECTED_URL}" \
    "write_line 's|^CONFIG_PAPILLON_OTA_URL=.*\$|CONFIG_PAPILLON_OTA_URL=\"${EXPECTED_URL}\"|' '${SDKCONFIG}'"

report "sdkconfig.defaults" "$(read_ota_url "${SDKCONFIG_DEFAULTS}")" "${EXPECTED_URL}" \
    "write_line 's|^CONFIG_PAPILLON_OTA_URL=.*\$|CONFIG_PAPILLON_OTA_URL=\"${EXPECTED_URL}\"|' '${SDKCONFIG_DEFAULTS}'"

if [[ -f "${CLOUD_FN_JS}" ]]; then
    report "云函数 DEFAULT_ENV_ID" "$(read_js_const "${CLOUD_FN_JS}" DEFAULT_ENV_ID)" "${TCB_ENV_ID}" \
        "write_line \"s|^const DEFAULT_ENV_ID = '.*'|const DEFAULT_ENV_ID = '${TCB_ENV_ID}'|\" '${CLOUD_FN_JS}'"

    report "云函数 DEFAULT_STORAGE_TENANT_ID" "$(read_js_const "${CLOUD_FN_JS}" DEFAULT_STORAGE_TENANT_ID)" "${STORAGE_TENANT_ID}" \
        "write_line \"s|^const DEFAULT_STORAGE_TENANT_ID = '.*'|const DEFAULT_STORAGE_TENANT_ID = '${STORAGE_TENANT_ID}'|\" '${CLOUD_FN_JS}'"
else
    printf '  – %-34s 跳过（跨仓库路径不存在）\n' "云函数 getFirmwareUrl"
    echo "      期望路径: ${CLOUD_FN_JS}"
fi

echo ""

# ---- 收尾 -----------------------------------------------------------------

if [[ ${MISMATCH} -eq 0 ]]; then
    echo "✅ 全部一致。"
    exit 0
fi

if [[ ${FIX} -eq 0 ]]; then
    echo "❌ ${MISMATCH} 项不一致。加 --fix 自动修正本地文件。"
    exit 1
fi

echo "⚠️  ${MISMATCH} 项不一致，已修正 ${FIXED} 项。修正后还需要："
echo ""
echo "  1) 重新构建固件（sdkconfig 变了会让设备指向新环境）："
echo "       bash scripts/build_v6_0_2.sh --release"
echo "     再串口重刷 —— OTA 本身无法更新自己的分发地址。"
echo ""
echo "  2) 重新部署云函数（右键 → 上传并部署：云端安装依赖）："
echo "       cd ../wechat_miniprogram/cloudfunctions/getFirmwareUrl"
echo ""
echo "  3) 复查：bash scripts/check_cloud_env.sh"
