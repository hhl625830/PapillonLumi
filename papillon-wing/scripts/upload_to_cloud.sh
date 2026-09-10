#!/usr/bin/env bash
# scripts/upload_to_cloud.sh
#
# 把 build_v6_0_2.sh 刚生成的 papillon-wing.bin + firmware_manifest.json 上传到
# 微信云开发云存储的 ota-firmware/ 目录,并自动给 manifest 补 binFileID。
#
# 用法:
#   export TCB_ENV=<env-id>          # 必填,云开发环境 ID(在 mp.weixin.qq.com → 云开发 → 设置 里看)
#   bash scripts/upload_to_cloud.sh
#
# 可选环境变量:
#   TCB_PATH=ota-firmware/           # 云存储目录,默认 ota-firmware/
#   BINARY_FILE=build_v6_0_2/papillon-wing.bin   # bin 文件路径,默认 build_v6_0_2/papillon-wing.bin
#
# 依赖:
#   1. @cloudbase/cli (npm i -g @cloudbase/cli)
#   2. 已通过 `tcb login` 登录微信开发者账号
#
# 行为:
#   1. 读 firmware_manifest.json (build 脚本刚生成)
#   2. 校验关键字段存在(version_code / version_name / size_bytes / sha256)
#   3. 用 tcb storage upload 上传 bin 到 <TCB_PATH>/papillon-wing.bin
#   4. 拿回 fileID
#   5. 给 manifest.json 补 binFileID + release_notes(若提供) + force_update 字段
#   6. 用 tcb storage upload 上传 manifest.json 到 cloud://<env>/<TCB_PATH>/manifest.json
#   7. 打印云函数触发地址(给小程序侧用)

set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# ---- 必填参数校验 ----
if [[ -z "${TCB_ENV:-}" ]]; then
    echo "❌ 缺环境变量 TCB_ENV(云开发环境 ID)" >&2
    echo "   export TCB_ENV=<env-id>" >&2
    echo "   env-id 在 mp.weixin.qq.com → 云开发 → 设置 里找" >&2
    exit 1
fi

TCB_PATH="${TCB_PATH:-ota-firmware/}"
BINARY_FILE="${BINARY_FILE:-build_v6_0_2/papillon-wing.bin}"
MANIFEST_FILE="${PROJECT_DIR}/firmware_manifest.json"

if [[ ! -f "${PROJECT_DIR}/${BINARY_FILE}" ]]; then
    echo "❌ bin 文件不存在: ${PROJECT_DIR}/${BINARY_FILE}" >&2
    echo "   请先跑: bash scripts/build_v6_0_2.sh" >&2
    exit 1
fi

if [[ ! -f "${MANIFEST_FILE}" ]]; then
    echo "❌ manifest 不存在: ${MANIFEST_FILE}" >&2
    echo "   请先跑: bash scripts/build_v6_0_2.sh" >&2
    exit 1
fi

if ! command -v tcb >/dev/null 2>&1; then
    echo "❌ 未安装 @cloudbase/cli" >&2
    echo "   npm install -g @cloudbase/cli" >&2
    echo "   然后跑: tcb login" >&2
    exit 1
fi

# CloudBase CLI 3.x uses the global default environment and positional cloud
# paths; select the requested environment once so all subsequent commands use it.
# NOTE: CloudBase CLI writes errors (including the "not logged in" one) to
# stdout, so redirecting only stdout would swallow the real failure reason.
if ! TCB_ENV_OUT=$(tcb env use "${TCB_ENV}" 2>&1); then
    echo "❌ tcb env use ${TCB_ENV} 失败:" >&2
    echo "${TCB_ENV_OUT}" >&2
    echo "" >&2
    echo "   常见原因:未登录。先跑 tcb login(会开浏览器授权),再重跑本脚本。" >&2
    exit 1
fi

# ---- 校验 manifest 关键字段 ----
echo "🔍 校验 firmware_manifest.json 字段..."
MISSING=()
for k in version_code version_name size_bytes sha256 build_date git_sha; do
    if ! jq -e ".${k}" "${MANIFEST_FILE}" >/dev/null 2>&1; then
        MISSING+=("${k}")
    fi
done
if [[ ${#MISSING[@]} -gt 0 ]]; then
    echo "❌ firmware_manifest.json 缺字段: ${MISSING[*]}" >&2
    exit 1
fi

VC=$(jq -r .version_code "${MANIFEST_FILE}")
VN=$(jq -r .version_name "${MANIFEST_FILE}")
SH=$(jq -r .sha256 "${MANIFEST_FILE}")
SZ=$(jq -r .size_bytes "${MANIFEST_FILE}")
echo "  version_name=${VN}  version_code=${VC}  size=${SZ}B"
echo "  sha256=${SH:0:16}..."

# ---- 上传 bin 到云存储 ----
echo ""
echo "📦 上传 bin 到 cloud://${TCB_ENV}/${TCB_PATH}papillon-wing.bin ..."
BIN_REMOTE_PATH="${TCB_PATH}papillon-wing.bin"
BIN_LOCAL="${PROJECT_DIR}/${BINARY_FILE}"

# CloudBase CLI 3.x returns the uploaded cloud path; older versions may return a
# file ID. Both forms are accepted by the cloud function.
UPLOAD_OUTPUT=$(tcb storage upload "${BIN_LOCAL}" "${BIN_REMOTE_PATH}" --json 2>&1)
# CloudBase CLI may mix progress messages with its JSON response even with --json.
UPLOAD_JSON=$(printf '%s\n' "${UPLOAD_OUTPUT}" | awk '
    /^[[:space:]]*\{/ { capturing=1 }
    capturing { print }
    capturing && /^[[:space:]]*\}[[:space:]]*$/ { closing_braces++ }
    capturing && closing_braces == 2 { exit }
')
BIN_FILE_ID=$(printf '%s\n' "${UPLOAD_JSON}" | jq -r '.FileId // .fileId // .data.fileId // .data.cloudPath // empty' 2>/dev/null || true)

if [[ -z "${BIN_FILE_ID}" ]]; then
    echo "❌ 上传失败,无法解析 fileID:" >&2
    echo "${UPLOAD_OUTPUT}" >&2
    exit 1
fi
echo "  ✅ fileID: ${BIN_FILE_ID}"

# ---- 给 manifest 补 binFileID + 其他云端字段 ----
echo ""
echo "📝 补 binFileID 到 manifest ..."
RELEASE_NOTES="${RELEASE_NOTES:-$(jq -r '.release_notes // ""' "${MANIFEST_FILE}")}"
FORCE_UPDATE="${FORCE_UPDATE:-$(jq -r '.force_update // false' "${MANIFEST_FILE}")}"

# 用 jq 更新(避免 sed 转义)
TMP_MANIFEST=$(mktemp)
jq --arg binFileID "${BIN_FILE_ID}" \
   --arg releaseNotes "${RELEASE_NOTES}" \
   --argjson forceUpdate "${FORCE_UPDATE}" \
   --arg firmwareBin "${BIN_REMOTE_PATH}" \
   '. + {
       binFileID: $binFileID,
       release_notes: $releaseNotes,
       force_update: $forceUpdate,
       firmware_bin: $firmwareBin,
       ota_url: ""                        # 切云存储后废弃,留空占位
   }' "${MANIFEST_FILE}" > "${TMP_MANIFEST}"
mv "${TMP_MANIFEST}" "${MANIFEST_FILE}"
echo "  ✅ manifest 已更新"

# ---- 上传 manifest.json 到云存储 ----
echo ""
echo "📦 上传 manifest 到 cloud://${TCB_ENV}/${TCB_PATH}manifest.json ..."
MANIFEST_REMOTE_PATH="${TCB_PATH}manifest.json"
MANIFEST_LOCAL="${MANIFEST_FILE}"

UPLOAD_OUTPUT=$(tcb storage upload "${MANIFEST_LOCAL}" "${MANIFEST_REMOTE_PATH}" --json 2>&1)
UPLOAD_JSON=$(printf '%s\n' "${UPLOAD_OUTPUT}" | awk '
    /^[[:space:]]*\{/ { capturing=1 }
    capturing { print }
    capturing && /^[[:space:]]*\}[[:space:]]*$/ { closing_braces++ }
    capturing && closing_braces == 2 { exit }
')
MANIFEST_FILE_ID=$(printf '%s\n' "${UPLOAD_JSON}" | jq -r '.FileId // .fileId // .data.fileId // .data.cloudPath // empty' 2>/dev/null || true)
if [[ -z "${MANIFEST_FILE_ID}" ]]; then
    echo "❌ 上传失败:" >&2
    echo "${UPLOAD_OUTPUT}" >&2
    exit 1
fi
echo "  ✅ fileID: ${MANIFEST_FILE_ID}"

# ---- 同时把 manifest 拷到 ota_server/(本地 LAN 测试 fallback)----
if [[ -d "${PROJECT_DIR}/ota_server" ]]; then
    cp "${MANIFEST_FILE}" "${PROJECT_DIR}/ota_server/firmware_manifest.json"
    cp "${PROJECT_DIR}/${BINARY_FILE}" "${PROJECT_DIR}/ota_server/papillon-wing.bin"
    echo "  📋 也拷到 ota_server/ (本地 LAN 测试 fallback)"
fi

# ---- 总结 ----
echo ""
echo "✅ 发版完成"
echo ""
echo "云存储路径:"
echo "  bin:      ${BIN_FILE_ID}"
echo "  manifest: ${MANIFEST_FILE_ID}"
echo ""
echo "下一步:"
echo "  1) 部署/更新云函数 getFirmwareUrl:"
echo "     cd ../wechat_miniprogram/cloudfunctions/getFirmwareUrl"
echo "     (右键 → 上传并部署:云端安装依赖)"
echo ""
echo "  2) 在 docs/FIRMWARE_RELEASES.md 登记这次发版"
echo ""
echo "  3) 设备的 sdkconfig 改:"
echo "     CONFIG_PAPILLON_OTA_URL=\"https://${TCB_ENV}.tcloudbaseapp.com/getFirmwareUrl?download=1\""
echo "     然后重新跑 build_v6_0_2.sh 把这个 URL 烧进固件"
echo "     (或保留 v1 的 LAN URL,本地测试用)"