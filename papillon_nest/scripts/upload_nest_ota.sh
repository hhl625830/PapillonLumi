#!/usr/bin/env bash
# scripts/upload_nest_ota.sh
#
# 把 release_nest_ota.py 生成的 manifest + 镜像上传到微信云开发云存储的
# ota-firmware/nest/ 目录,并给 manifest 补 binFileID。
#
# 用法:
#   bash scripts/upload_nest_ota.sh
#
# 前置:
#   1) python3 scripts/release_nest_ota.py build/papillon_nest.bin --version 1.1.0 --key <release.pem>
#   2) npm i -g @cloudbase/cli && tcb login
#   3) 云函数 getNestManifest 已部署(小程序开发者工具右键 "上传并部署")
#
# 可选环境变量:
#   TCB_ENV=<env-id>                  # 云环境,默认取 cloud_env.conf
#   TCB_PATH=ota-firmware/nest/       # 云存储目录
#   BINARY_FILE=build/papillon_nest.bin
#   MANIFEST_FILE=build/nest_manifest.json
#
# 为什么镜像文件名带 version(不可变发布):
#   manifest 和镜像是两次独立上传,中间永远有一个窗口。若镜像用固定名同名覆盖,
#   窗口内拉到 manifest 的设备会拿到「旧 manifest + 新镜像」—— digest 对不上,
#   设备报 err=11 而云端一切正常,是最难查的一类失败。文件名带版本号后,
#   旧 manifest 指向的旧镜像仍在,窗口消失。
#   代价:云存储会随发布累积镜像。**不要删旧的** —— 可能还有设备正持着旧
#   manifest 在下载。

set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# ---- 云环境:优先本仓库的 cloud_env.conf,回退到 papillon_wing 那一份 ----
for CANDIDATE in \
    "${PROJECT_DIR}/cloud_env.conf" \
    "${PROJECT_DIR}/../papillon_wing/cloud_env.conf"; do
    if [[ -f "${CANDIDATE}" ]]; then
        # shellcheck source=/dev/null
        source "${CANDIDATE}"
        break
    fi
done
TCB_ENV="${TCB_ENV:-${TCB_ENV_ID:-}}"

if [[ -z "${TCB_ENV}" ]]; then
    echo "❌ 云开发环境 ID 未确定" >&2
    echo "   建 ${PROJECT_DIR}/cloud_env.conf 写 TCB_ENV_ID=<env-id>," >&2
    echo "   或 export TCB_ENV=<env-id> 临时覆盖。" >&2
    exit 1
fi

TCB_PATH="${TCB_PATH:-ota-firmware/nest/}"
BINARY_FILE="${BINARY_FILE:-build/papillon_nest.bin}"
MANIFEST_FILE="${MANIFEST_FILE:-build/nest_manifest.json}"
MANIFEST_LOCAL="${PROJECT_DIR}/${MANIFEST_FILE}"

if ! command -v jq >/dev/null 2>&1; then
    echo "❌ 未安装 jq(解析 manifest 与 tcb 输出需要)" >&2
    exit 1
fi
if ! command -v tcb >/dev/null 2>&1; then
    echo "❌ 未安装 @cloudbase/cli" >&2
    echo "   npm install -g @cloudbase/cli && tcb login" >&2
    exit 1
fi
if [[ ! -f "${MANIFEST_LOCAL}" ]]; then
    echo "❌ manifest 不存在: ${MANIFEST_LOCAL}" >&2
    echo "   先跑: python3 scripts/release_nest_ota.py build/papillon_nest.bin --version X.Y.Z --key <key.pem>" >&2
    exit 1
fi
if [[ ! -f "${PROJECT_DIR}/${BINARY_FILE}" ]]; then
    echo "❌ 镜像不存在: ${PROJECT_DIR}/${BINARY_FILE}" >&2
    exit 1
fi

# ---- 校验 manifest 字段 ----
echo "🔍 校验 manifest 字段..."
MISSING=()
for k in version sha256 sig total_size; do
    if ! jq -e ".${k}" "${MANIFEST_LOCAL}" >/dev/null 2>&1; then
        MISSING+=("${k}")
    fi
done
if [[ ${#MISSING[@]} -gt 0 ]]; then
    echo "❌ manifest 缺字段: ${MISSING[*]}" >&2
    exit 1
fi

VN=$(jq -r .version "${MANIFEST_LOCAL}")
SH=$(jq -r .sha256 "${MANIFEST_LOCAL}")
SZ=$(jq -r .total_size "${MANIFEST_LOCAL}")
SW=$(jq -r '.signed_with // "UNKNOWN"' "${MANIFEST_LOCAL}")
echo "  version=${VN}  size=${SZ}B  signed_with=${SW}"

if [[ "${SW}" == "TEST" ]]; then
    echo ""
    echo "⚠️  这份 manifest 用的是仓库里的 TEST 密钥。" >&2
    echo "   任何拿到仓库的人都能签出被设备接受的镜像 —— 只能用于联调。" >&2
    read -r -p "   确认继续上传? [y/N] " ANSWER
    [[ "${ANSWER}" =~ ^[Yy]$ ]] || { echo "已取消"; exit 1; }
fi

# ---- 上传前自证:本地字节 == manifest 描述的那一份 ----
LOCAL_SHA=$(shasum -a 256 "${PROJECT_DIR}/${BINARY_FILE}" | cut -d' ' -f1)
if [[ "${LOCAL_SHA}" != "${SH}" ]]; then
    echo "❌ 待上传的镜像与 manifest 不符,拒绝上传:" >&2
    echo "     file:     ${BINARY_FILE}" >&2
    echo "     sha256:   ${LOCAL_SHA}" >&2
    echo "     manifest: ${SH}" >&2
    echo "   常见原因:签名之后又重新构建了一次。请重新跑 release_nest_ota.py。" >&2
    exit 1
fi
echo "  ✅ 本地 sha256 与 manifest 一致"

if ! TCB_ENV_OUT=$(tcb env use "${TCB_ENV}" 2>&1); then
    echo "❌ tcb env use ${TCB_ENV} 失败:" >&2
    echo "${TCB_ENV_OUT}" >&2
    echo "   常见原因:未登录。先跑 tcb login。" >&2
    exit 1
fi

# ---- 上传镜像(文件名带版本号 = 不可变发布)----
BIN_REMOTE_PATH="${TCB_PATH}papillon_nest-${VN}.bin"
echo ""
echo "📦 上传镜像到 cloud://${TCB_ENV}/${BIN_REMOTE_PATH} ..."
UPLOAD_OUTPUT=$(tcb storage upload "${PROJECT_DIR}/${BINARY_FILE}" "${BIN_REMOTE_PATH}" --json 2>&1)
# tcb 会把进度信息混进 stdout,只截取 JSON 部分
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

# ---- 补 binFileID 到 manifest ----
TMP_MANIFEST=$(mktemp)
jq --arg binFileID "${BIN_FILE_ID}" --arg firmwareBin "${BIN_REMOTE_PATH}" \
   '. + { binFileID: $binFileID, firmware_bin: $firmwareBin }' \
   "${MANIFEST_LOCAL}" > "${TMP_MANIFEST}"
mv "${TMP_MANIFEST}" "${MANIFEST_LOCAL}"
echo "  ✅ manifest 已补 binFileID"

# ---- 上传 manifest ----
MANIFEST_REMOTE_PATH="${TCB_PATH}manifest.json"
echo ""
echo "📦 上传 manifest 到 cloud://${TCB_ENV}/${MANIFEST_REMOTE_PATH} ..."
UPLOAD_OUTPUT=$(tcb storage upload "${MANIFEST_LOCAL}" "${MANIFEST_REMOTE_PATH}" --json 2>&1)
UPLOAD_JSON=$(printf '%s\n' "${UPLOAD_OUTPUT}" | awk '
    /^[[:space:]]*\{/ { capturing=1 }
    capturing { print }
    capturing && /^[[:space:]]*\}[[:space:]]*$/ { closing_braces++ }
    capturing && closing_braces == 2 { exit }
')
MANIFEST_FILE_ID=$(printf '%s\n' "${UPLOAD_JSON}" | jq -r '.FileId // .fileId // .data.fileId // .data.cloudPath // empty' 2>/dev/null || true)
if [[ -z "${MANIFEST_FILE_ID}" ]]; then
    echo "❌ manifest 上传失败:" >&2
    echo "${UPLOAD_OUTPUT}" >&2
    exit 1
fi
echo "  ✅ fileID: ${MANIFEST_FILE_ID}"

echo ""
echo "✅ 发版完成"
echo ""
echo "云存储:"
echo "  镜像:     ${BIN_FILE_ID}"
echo "  manifest: ${MANIFEST_FILE_ID}"
echo ""
echo "下一步:"
echo "  1) 部署云函数 getNestManifest(首次或改过代码时):"
echo "     wechat_miniprogram/cloudfunctions/getNestManifest → 右键 上传并部署"
echo ""
echo "  2) 设备侧 manifest URL 改为(然后重新编译烧录):"
echo "     CONFIG_PAPILLON_NEST_OTA_MANIFEST_URL=\"https://<Domain>/getNestManifest\""
echo ""
echo "     ⚠️ Domain 不是 ${TCB_ENV}.tcloudbaseapp.com —— 那个域名没有 HTTP 访问"
echo "     服务,访问会返回 418。真实域名用下面这条命令查:"
echo "         tcb routes list -e ${TCB_ENV}"
echo "     形如 <env>-<tenant>.ap-<region>.app.tcloudbase.com"
echo ""
echo "  3) 云端必须有 /getNestManifest 的 HTTP 路由(云开发控制台 → HTTP 访问服务),"
echo "     否则设备拿到 404 INVALID_PATH。该路由 tcb routes add 建不了 —— 两个域名"
echo "     都报 system internal domain,只能在控制台建。"
echo ""
echo "ℹ️  镜像文件名含版本号(${VN}),是不可变发布。旧版本镜像请勿删除 ——"
echo "   可能仍有设备持着旧 manifest 在下载。"
