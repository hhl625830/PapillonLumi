# getFirmwareUrl 云函数 — OTA 固件分发

> 设备端的 `CONFIG_PAPILLON_OTA_URL` 指向本云函数的 HTTP 触发地址（详见 [`docs/architecture.md`](../../docs/architecture.md)）。
> 设备在 OTA 阶段会调用本函数拿「云端最新版本」和「固件 HTTPS URL」，决定是否升级以及从哪里下载。

---

## 1. 工作机制

```
设备连上 Wi-Fi 后 (OTA 流程触发)
  → HTTPS GET https://<env>.tcloudbaseapp.com/getFirmwareUrl?download=1
  → 本云函数返回 302,重定向到固件临时 HTTPS URL
  → 设备跟随重定向下载固件
  → 写到 ota_1 分区 → set_boot_partition → 重启
```

小程序侧也可以独立调用本函数（仅查最新版本，不取 URL）：

```js
wx.cloud.callFunction({
  name: 'getFirmwareUrl',
  data: { currentVersionCode: 100, manifestOnly: true }
}).then(res => {
  // res.result = { needUpdate, latestVersion, latestVersionCode, releaseNotes, ... }
})
```

---

## 2. 路径约定（重要！）

发版时**只用覆盖同名文件**，路径不变：

| 路径 | 类型 | 用途 |
|---|---|---|
| `cloud://<env>/ota-firmware/papillon.bin` | 固件 | ESP32 实际拉取的目标 bin |
| `cloud://<env>/ota-firmware/manifest.json` | 元数据 | 版本号、SHA256、fileID、release notes |

> ⚠️ 这两个路径是**硬编码约定**。改路径必须同步更新 `index.js` 里的 `MANIFEST_PATH` 和 `index.wxml` 里的提示文案。

---

## 3. manifest.json 结构（与固件 `firmware_manifest.json` 对齐）

> 字段命名严格使用 `snake_case`，跟固件项目 [`papillon/firmware_manifest.json`](../../papillon/firmware_manifest.json) 完全一致。
> 这样**设备烧死的版本 / 云端的 manifest / 文档登记**三处字段一一对应，调试时一眼对齐。

发版时由 `papillon/scripts/upload_to_cloud.sh` 自动写入云存储：

```json
{
  "product": "papillon-butterfly",
  "version_code": 2,
  "version_name": "1.2.0",
  "build": 2,
  "git_sha": "393c82c9",
  "build_date": "2026-09-04T05:07:35Z",
  "firmware_bin": "ota-firmware/papillon.bin",
  "size_bytes": 1241024,
  "sha256": "6d45f3e9eb94668a75006bd36df0ddf83de42924d49929b79723a2eceda24316",
  "ota_url": "",
  "binFileID": "cloud://papillon-env-xxx-1300000000/ota-firmware/papillon.bin",
  "release_notes": "修复日出守候提前触发；温湿度阈值优化",
  "force_update": false
}
```

### 字段来源分两类

| 字段 | 来源 | 说明 |
|---|---|---|
| `product` / `version_code` / `version_name` / `build` / `git_sha` / `build_date` / `size_bytes` / `sha256` / `firmware_bin` | **固件 build 脚本** `papillon/scripts/build_v6_0_2.sh` 写到 `papillon/firmware_manifest.json` | 固件烧死的版本 + git 信息 + bin 哈希 |
| `binFileID` | **upload_to_cloud.sh 上传时** 自动写入（拿云存储返回的 fileID） | 云存储特有的「文件身份证」 |
| `release_notes` / `force_update` | **人工** 维护（upload 时可通过环境变量传入） | 给小程序展示 + 强制升级控制 |
| `ota_url` | 留空（废弃，云函数不再用） | 兼容老字段 |

| 字段 | 类型 | 必填 | 说明 |
|---|---|---|---|
| `product` | string | - | 产品代号，默认 `papillon-butterfly` |
| `version_name` | string | ✅ | 语义化版本号,显示给用户看（如 "1.2.0"）。**不参与 OTA 判新** |
| `version_code` | number | ✅ | 单调递增整数,设备用这个比较（1/2/3...）。**OTA 判新唯一依据** |
| `build` | number | - | 同 version_code，冗余字段，便于人工识别 |
| `git_sha` | string (8) | ✅ | `git rev-parse --short=8`,固件代码 commit |
| `build_date` | string (ISO UTC) | ✅ | 编译时 UTC 时间戳,如 `2026-09-04T05:07:35Z` |
| `firmware_bin` | string | - | 云端路径,如 `ota-firmware/papillon.bin` |
| `size_bytes` | number | ✅ | bin 字节数,设备用于预估下载时间和完整性校验 |
| `sha256` | string (hex) | ✅ | bin 的 SHA256（hex 小写）。设备下载后必须校验 |
| `binFileID` | string (cloud://...) | ✅ | 上传固件时云开发返回的真实 fileID |
| `release_notes` | string | - | 显示在 OTA 区版本对比卡下方的更新说明 |
| `force_update` | boolean | - | 默认 false。设 true 时即使设备版本 ≥ 云端也强制升级 |

---

## 4. 完整发版流程（每次发布新固件做的事）

```bash
# 1. 编译固件（ESP-IDF）
cd ~/esp/papillon_butterfly
idf.py build
# 产出: build/papillon.bin

# 2. 计算 SHA256 + 大小
SHA=$(sha256sum build/papillon.bin | awk '{print $1}')
SIZE=$(stat -c%s build/papillon.bin)
echo "sha256=$SHA size=$SIZE"

# 3. 上传 bin 到云存储
#    微信开发者工具 → 云开发 → 存储 → 上传文件
#    路径: ota-firmware/papillon.bin   (同名覆盖)
#    上传完控制台会显示这个文件的 fileID（完整 cloud://... 路径）

# 4. 写 manifest.json
cat > /tmp/manifest.json <<EOF
{
  "version": "1.2.0",
  "versionCode": 120,
  "binFileID": "<粘贴步骤3拿到的 fileID>",
  "sha256": "$SHA",
  "size": $SIZE,
  "releaseNotes": "修复 X;优化 Y"
}
EOF

# 5. 上传 manifest.json 到云存储
#    路径: ota-firmware/manifest.json   (同名覆盖)

# 6. 完成。下次有用户触发 OTA → 设备自动拿新版本
```

> 💡 **可选自动化**：把 3-5 步写成 `scripts/release.sh`，跑一行搞定。
> 上传 bin 可以用 [云开发 CLI](https://developers.weixin.qq.com/miniprogram/dev/wxcloud/reference-cli/)：
> ```bash
> tcb storage upload build/papillon.bin -e <env-id> -p ota-firmware/
> ```

---

## 5. 云函数返回格式

### 5.1 设备下载模式

设备请求 `GET /getFirmwareUrl?download=1` 时，云函数返回 `302`，并通过
`Location` 指向云存储固件的临时 HTTPS 地址。临时地址有效期为 2 小时，设备应立即开始下载。

### 5.2 不需要升级

```json
{
  "code": 0,
  "needUpdate": false,
  "latestVersion": "1.2.0",
  "latestVersionCode": 120
}
```

### 5.3 需要升级

```json
{
  "code": 0,
  "needUpdate": true,
  "forceUpdate": false,
  "url": "https://xxx.tcb.qcloud.la/ota-firmware/papillon.bin?sign=...&t=...&fc=...",
  "sha256": "9b8c4f2e...",
  "size": 712448,
  "version": "1.2.0",
  "versionCode": 120,
  "releaseNotes": "修复日出守候提前触发；温湿度阈值优化"
}
```

> ⚠️ `url` 是**临时链接,2 小时过期**。设备端在拿到 URL 后必须立刻开始下载,不要缓存。
> 一次 OTA 流程（Wi-Fi 连上 → 拉固件 → 写分区 → 重启）通常 1-2 分钟内完成,2h 足够。

### 5.4 manifestOnly 模式（小程序侧查版本用）

请求：`{ currentVersionCode: 100, manifestOnly: true }`

响应：
```json
{
  "code": 0,
  "needUpdate": true,
  "latestVersion": "1.2.0",
  "latestVersionCode": 120,
  "releaseNotes": "修复日出守候提前触发；温湿度阈值优化",
  "size": 712448,
  "sha256": "9b8c4f2e...",
  "forceUpdate": false
}
```

> 注意：`manifestOnly` 模式下**不返回 `url`**（省一次 getTempFileURL 调用，避免每次打开小程序都生成临时链接）。

### 5.5 错误响应

```json
{ "errMsg": "manifest.json 不存在或为空,请先在云存储 ota-firmware/ 目录下上传" }
{ "errMsg": "manifest 字段缺失: binFileID, sha256" }
{ "errMsg": "固件 fileID 无效或文件已删除: cloud://..." }
```

---

## 6. 部署步骤

1. 微信开发者工具 → 顶部「云开发」→ 开通云环境（如已开通跳过）。
2. 右键 `cloudfunctions/getFirmwareUrl/` 文件夹 → 「上传并部署：云端安装依赖」。
3. 部署完成后，云函数列表里会看到 `getFirmwareUrl`。
4. 触发地址会自动生成：`<env>.tcloudbaseapp.com/getFirmwareUrl`，设备端固件代码里填这个 URL 即可。

---

## 7. 设备端集成（待办，给固件同学）

固件里的 `CONFIG_PAPILLON_OTA_URL` 改为：

```
CONFIG_PAPILLON_OTA_URL="https://<your-env>.tcloudbaseapp.com/getFirmwareUrl"
```

OTA 流程变化（伪代码）：

```c
// main/ota_task.c
void ota_task(void *arg) {
    // 1. GET CONFIG_PAPILLON_OTA_URL,拿到 JSON
    char *json = https_get(CONFIG_PAPILLON_OTA_URL);
    cJSON *root = cJSON_Parse(json);
    int need_update = cJSON_GetObjectItem(root, "needUpdate")->valueint;
    
    if (need_update) {
        const char *url = cJSON_GetObjectItem(root, "url")->valuestring;
        const char *sha = cJSON_GetObjectItem(root, "sha256")->valuestring;
        int size = cJSON_GetObjectItem(root, "size")->valueint;
        
        // 2. 用 esp_https_ota 下载 url,边下边算 SHA256 比对 sha
        // 3. 校验通过 → esp_ota_set_boot_partition → esp_restart
    }
    free(json);
    vTaskDelete(NULL);
}
```

---

## 8. 调试 / 常见问题

| 问题 | 检查 |
|---|---|
| 云函数返回 `manifest.json 不存在` | 云开发控制台 → 存储 → 是否有 `ota-firmware/manifest.json` |
| 返回 `manifest 字段缺失` | manifest.json 缺字段,对照 §3 的字段表 |
| 返回 `固件 fileID 无效或文件已删除` | 检查 `binFileID` 字段是否是 `cloud://` 开头的完整路径 |
| `needUpdate` 永远是 false | 检查 `versionCode` 是否单调递增；强制升级可以传 `force: true` 或 manifest 里设 `forceUpdate: true` |
| 设备拿到 URL 但下载失败 | 检查 ESP-IDF 编译选项：`CONFIG_ESP_HTTPS_OTA_ALLOW_HTTP=y` 必须**关**,只用 HTTPS |

---

## 9. 与 getSunTimes 的关系（getSunTimes 已于 2026-10-18 归档）

历史上两个云函数完全独立：

| 云函数 | 调用者 | 触发时机 | 现状 |
|---|---|---|---|
| `getSunTimes` | 小程序 | 用户点「获取今日日出日落」 | 已归档至 `_archive/getSunTimes/`，不再部署；日出日落改本地计算 |
| `getFirmwareUrl` | 设备 + 小程序 | 设备 OTA 时 / 小程序查最新版本号 | 在用 |

部署顺序无所谓，互不影响。`config.json` 白名单也不重叠（getSunTimes 走外网 HTTP,本函数走云存储 SDK API）。getSunTimes 归档后本函数不受影响，可独立部署。
