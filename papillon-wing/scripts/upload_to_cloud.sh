#!/usr/bin/env bash
# scripts/upload_to_cloud.sh
#
# 把 build_v6_0_2.sh 刚生成的 papillon-wing.bin + firmware_manifest.json 上传到
# 微信云开发云存储的 ota-firmware/ 目录,并自动给 manifest 补 binFileID。
#
# 用法:
#   bash scripts/upload_to_cloud.sh
#
#   云环境 ID 从仓库根的 cloud_env.conf 读（唯一真相源），不需要手动 export。
#   改云环境时改 cloud_env.conf，然后跑 bash scripts/check_cloud_env.sh 确认
#   sdkconfig 与云函数都跟上了。
#
# 可选环境变量:
#   TCB_ENV=<env-id>                 # 临时覆盖 cloud_env.conf 里的环境
#   TCB_PATH=ota-firmware/           # 云存储目录,默认取 cloud_env.conf 的 OTA_STORAGE_PATH
#   BINARY_FILE=build_v6_0_2/papillon-wing.bin   # bin 文件路径（找不到归档时才用）
#   RELEASE_NOTES="..."              # 用户在升级页看到的发版说明
#   FORCE_UPDATE=true                # 即使版本号相同也提示升级
#
# 依赖:
#   1. @cloudbase/cli (npm i -g @cloudbase/cli)
#   2. 已通过 `tcb login` 登录微信开发者账号
#
# 行为:
#   1. 读 firmware_manifest.json (build 脚本刚生成)
#   2. 校验关键字段存在(version_code / version_name / size_bytes / sha256)
#   3. 用 tcb storage upload 上传 bin 到 <TCB_PATH>/papillon-wing-<version_code>.bin
#   4. 拿回 fileID
#   5. 给 manifest.json 补 binFileID + release_notes(若提供) + force_update 字段
#   6. 用 tcb storage upload 上传 manifest.json 到 cloud://<env>/<TCB_PATH>/manifest.json
#   7. 打印云函数触发地址(给小程序侧用)
#
# 为什么 bin 的文件名里带 version_code(不可变发布):
#   manifest 和 bin 是两次独立上传,中间永远有一个窗口。若 bin 用固定名同名覆盖,
#   窗口内拉 manifest 的设备会拿到「旧 manifest + 新 bin」——按 shasum 对不上,
#   而设备侧不比对 manifest 的 sha256,于是静默装上一份描述不符的镜像。
#   文件名带上发布号后,旧 manifest 指向的旧 bin 仍然在,窗口消失。
#
#   代价:云存储会随发布累积 bin。**不要删旧的** —— 可能还有设备正持着旧
#   manifest 下载。云存储按量计费,一个 1.3 MB 的镜像可以忽略不计。
#
#   注意 version_code 必须已经 --release 过(build_v6_0_2.sh --release),
#   否则它是上一个发布号,会上传成覆盖旧发布件的同名文件。

set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

# ---- 云环境：真相源是仓库根的 cloud_env.conf ----
# 仍可用 export TCB_ENV=... 覆盖（临时切环境），但默认不需要手动传。
CLOUD_ENV_FILE="${PROJECT_DIR}/cloud_env.conf"
if [[ -f "${CLOUD_ENV_FILE}" ]]; then
    # shellcheck source=/dev/null
    source "${CLOUD_ENV_FILE}"
fi
TCB_ENV="${TCB_ENV:-${TCB_ENV_ID:-}}"

if [[ -z "${TCB_ENV}" ]]; then
    echo "❌ 云开发环境 ID 未确定" >&2
    echo "   在 ${CLOUD_ENV_FILE} 里设置 TCB_ENV_ID（推荐），" >&2
    echo "   或 export TCB_ENV=<env-id> 临时覆盖。" >&2
    echo "   env-id 在 mp.weixin.qq.com → 云开发 → 设置 里找" >&2
    exit 1
fi

TCB_PATH="${TCB_PATH:-${OTA_STORAGE_PATH:-ota-firmware/}}"
BINARY_FILE="${BINARY_FILE:-build_v6_0_2/papillon-wing.bin}"
MANIFEST_FILE="${PROJECT_DIR}/firmware_manifest.json"

# 优先改用 --release 时冻结的归档 manifest。
# firmware_manifest.json 每次构建都会被重写,所以发布之后只要再构建一次,它描述的
# 就不再是这个发布号了 —— bin 有归档副本、元数据却对不上,自检会直接拒传。
# 归档那份 firmware_manifest-<version_code>.json 才是这次发布当时的权威元数据。
PROBE_VC=$(jq -r '.version_code // empty' "${MANIFEST_FILE}" 2>/dev/null || true)
if [[ -n "${PROBE_VC}" && -f "${PROJECT_DIR}/firmware_manifest-${PROBE_VC}.json" ]]; then
    MANIFEST_FILE="${PROJECT_DIR}/firmware_manifest-${PROBE_VC}.json"
    echo "ℹ️  使用归档 manifest firmware_manifest-${PROBE_VC}.json（firmware_manifest.json 已被后续构建改写）"
fi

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

# ---- 选源文件：优先用 --release 归档的那份 ----
# 归档名带发布号，保存的是那次发布当时的确切字节。build_v6_0_2/papillon-wing.bin
# 会被之后任何一次构建原地覆盖，拿它上传有可能发布一份与 manifest 不符的镜像。
ARCHIVED_BIN="${PROJECT_DIR}/build_v6_0_2/papillon-wing-${VC}.bin"
if [[ -f "${ARCHIVED_BIN}" ]]; then
    BIN_LOCAL="${ARCHIVED_BIN}"
else
    BIN_LOCAL="${PROJECT_DIR}/${BINARY_FILE}"
    echo "⚠️  未找到归档 build_v6_0_2/papillon-wing-${VC}.bin，改用 ${BINARY_FILE}"
fi

# 上传前自证：即将上传的字节 == manifest 描述的那一份。manifest 的 sha256 是
# 这个版本唯一的身份，一旦上传的 .bin 被后续构建换掉，云端就会宣传一个
# 谁也没校验过、也不对应任何源码状态的文件名。
LOCAL_SHA=$(shasum -a 256 "${BIN_LOCAL}" | cut -d' ' -f1)
if [[ "${LOCAL_SHA}" != "${SH}" ]]; then
    echo "❌ 待上传的 bin 与 manifest 不符，拒绝上传:" >&2
    echo "     file:     ${BIN_LOCAL}" >&2
    echo "     sha256:   ${LOCAL_SHA}" >&2
    echo "     manifest: ${SH}" >&2
    echo "   常见原因:发布之后又跑了一次普通构建(它会原地覆盖 .bin)," >&2
    echo "   或 BINARY_FILE 指到了别的文件。请重新用 --release 构建后再上传。" >&2
    exit 1
fi
echo "  ✅ 本地 sha256 与 manifest 一致"

# ---- 上传 bin 到云存储 ----
# 文件名带 version_code = 不可变发布(原因见文件头)。VC 上面已从 manifest 读出。
echo ""
echo "📦 上传 bin 到 cloud://${TCB_ENV}/${TCB_PATH}papillon-wing-${VC}.bin ..."
BIN_REMOTE_PATH="${TCB_PATH}papillon-wing-${VC}.bin"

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
    # 带版本号的名字与云端一致(便于核对);固定名给 LAN 测试用 —— 那种场景下
    # 固件的 OTA_URL 是写死的,文件名不能变。
    cp "${PROJECT_DIR}/${BINARY_FILE}" "${PROJECT_DIR}/ota_server/papillon-wing-${VC}.bin"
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
echo "ℹ️  bin 文件名含发布号(${VC}),是不可变发布。旧版本的 bin 请勿删除 ——"
echo "   可能仍有设备持着旧 manifest 在下载。云存储按量计费,可忽略这点体积。"
echo ""
echo "下一步:"
echo "  1) 部署/更新云函数 getFirmwareUrl:"
echo "     cd ../wechat_miniprogram/cloudfunctions/getFirmwareUrl"
echo "     (右键 → 上传并部署:云端安装依赖)"
echo ""
echo "  2) 发版日志已由 build_v6_0_2.sh 自动登记(docs/FIRMWARE_RELEASES.md,"
echo "     同一 commit 反复构建会自动折叠),无需手工补。"
echo "     若要给小程序用户看发版说明,下次这样跑(会写进 manifest.release_notes):"
echo "     RELEASE_NOTES=\"修复了 XX\" bash scripts/upload_to_cloud.sh"
echo ""
echo "  3) 设备的 sdkconfig 改:"
echo "     CONFIG_PAPILLON_OTA_URL=\"https://${TCB_ENV}.tcloudbaseapp.com/getFirmwareUrl?download=1\""
echo "     然后重新跑 build_v6_0_2.sh 把这个 URL 烧进固件"
echo "     (或保留 v1 的 LAN URL,本地测试用)"