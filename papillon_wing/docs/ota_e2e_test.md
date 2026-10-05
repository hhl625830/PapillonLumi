# 小程序 OTA 升级 · 端到端测试清单

> 适用：nest 控制终端 ↔ 电子蝴蝶 之外的另一条链路——**小程序（BLE）→ 电子蝴蝶 → 连 Wi-Fi → 从 OTA_URL 下载 → 应用重启**。
> 本文是「真机怎么测」的操作手册；版本方案与契约见 `firmware_versioning.md`。

## 0.1 发布物和来源

每次发布先在项目根目录执行：

```bash
bash scripts/build_v6_0_2.sh
```

最新固件取自：

```text
build_v6_0_2/papillon_wing.bin
```

同一次构建生成的以下文件必须保持配套：

```text
firmware_manifest.json
build_v6_0_2/papillon_wing.bin
docs/FIRMWARE_RELEASES.md
```

检查 manifest 与固件一致：

```bash
cat firmware_manifest.json
shasum -a 256 build_v6_0_2/papillon_wing.bin
```

确认 `version_code` 大于线上设备版本后，再上传发布。

## 0.2 正式云存储发布

正式发布需要 CloudBase CLI、登录状态和云开发环境 ID：

```bash
npm install -g @cloudbase/cli
tcb login
export TCB_ENV="你的云开发环境ID"
bash scripts/upload_to_cloud.sh
```

脚本默认把文件放到：

```text
cloud://<TCB_ENV>/ota-firmware/papillon_wing.bin
cloud://<TCB_ENV>/ota-firmware/manifest.json
```

上传脚本会把 bin 的 `binFileID` 写进 manifest，并再次上传 manifest。小程序云函数
从 `ota-firmware/manifest.json` 读取最新版本，再为 `binFileID` 生成临时下载地址。

设备请求 `getFirmwareUrl?download=1` 时，云函数返回 302，重定向到云存储的临时
固件地址；默认调用仍返回 JSON，供小程序读取版本和校验信息。正式云端 OTA 需要先
把这个带 `?download=1` 的地址编译进固件，再进行真机验证。

## 0. 本机已验证的部分（无需硬件）

| 验证项 | 结果 |
| --- | --- |
| 固件编译进 OTA_URL | `strings papillon_wing.bin` 含 `http://192.168.1.13:8070/papillon_wing.bin` ✓ |
| 本地 HTTP 服务器可达 | `curl` 返回 HTTP 200 / 1,241,024 B / octet-stream ✓ |
| 下载完整性 | 服务器 bin 的 SHA-256 与 `firmware_manifest.json` 完全一致（`6d45f3e9…`）✓ |
| 版本戳 | 固件 `version_code=2`（语义 `1.2.0`，build `2026-09-04T05:07:35Z`）✓ |

> 即：**服务端下载链路 + 固件 OTA 就绪**两段已打通。剩下「板子实际下载重启」「小程序 BLE 触发」两段需要真机，做不了。

## 1. 局域网 OTA 前提（需你提供）

1. **物理蝴蝶板**（ESP32-C3），已烧录**任意旧版固件**（`version_code < 2`）。否则 FW_VERSION 比对不会触发升级。
2. **小程序真机**，或电脑 BLE 工具（nRF Connect / 自写 bleak 脚本）模拟小程序写特征。
3. 蝴蝶板与运行 OTA 服务器的 Mac **在同一 Wi-Fi 子网**。
4. 固件中的 `CONFIG_PAPILLON_OTA_URL` 已指向 Mac 的局域网地址，例如：
  `http://192.168.1.13:8070/papillon_wing.bin`。
5. OTA 服务器进程保持运行。

## 2. 触发流程（小程序 / BLE 等价）

1. 小程序连接蝴蝶 BLE（设备名 `PAPILLON`）。
2. 读 `FW_VERSION` 特征（UUID `9f7d0007`）→ 获取设备当前 `version_code`。
3. 读取同一发布物的 manifest，比对 `server_version_code > device_version_code`。
4. 写 `WIFI_CRED` 特征（UUID `9f7d0006`）：**首字节 = 总长度**，随后 `SSID\0PASSWORD` 分块写入。
5. 发 `START_OTA` 命令：写 `COMMAND` 特征（UUID `9f7d0003`，payload = `0x19`）。
6. 蝴蝶：连 Wi-Fi → 从编译进固件的 `CONFIG_PAPILLON_OTA_URL` 下载 bin → 校验 → 重启。
7. 重启后重新读取 `FW_VERSION`，确认它等于发布 manifest 的 `version_code`。

小程序 OTA 面板的小圆点状态：
- 灰色：未配置 Wi-Fi。
- 黄色：设备已收到 Wi-Fi 凭据，正在等待连接。
- 绿色：设备已连上 Wi-Fi。
- 红色：Wi-Fi 凭据无效或连接失败。

## 3. 预期日志（蝴蝶串口）

```
I papillon: command START OTA
I papillon_ota: OTA: using Wi-Fi "<ssid>"
I papillon_ota: starting OTA download from http://192.168.1.13:8070/papillon_wing.bin
I papillon_ota: OTA complete, restarting into new firmware
```
重启后：
```
I (boot) FW version_code = 2   // 读 FW_VERSION 特征确认
```

## 4. Pass / Fail 判据

- **Pass**：板子重启后 `FW_VERSION` 的 `version_code` 从 <2 变为 2，灯效正常，无反复回滚。
- **Fail（任一项）**：
  - 卡在下载（HTTP 超时 / 连接拒绝）
  - Wi-Fi 连不上（SSID/密码格式错）
  - 镜像校验失败（`ESP_ERR_OTA_VALIDATE_FAILED`，bin 损坏或分区不匹配）

## 5. 常见问题排查

| 现象 | 排查 |
| --- | --- |
| 下载超时 / 连接拒绝 | 确认 `192.168.1.13:8070` 可达、`ota_server/httpd.log` 中进程在跑、板子与 Mac 同子网 |
| `OTA rejected: PAPILLON_OTA_URL is not configured` | 固件没编进 URL（重编前确认 `sdkconfig` 第 792 行非空） |
| Wi-Fi 连接失败 | 确认 `WIFI_CRED` 格式：`[total_len][SSID\0PASSWORD]`，首字节为后续总字节数 |
| HTTP vs HTTPS 报错 | 开发用 **HTTP 明文**（`cert_pem=NULL`，不验证服务器身份）；生产应换 HTTPS + 嵌入 CA |
| 升级后灯效异常 | 旧版本_code 上报是否正确；回滚看串口 `image validation failed` |

## 6. 发布局域网 OTA 文件并启动服务器

将最新构建物复制到服务器目录：

```bash
cp build_v6_0_2/papillon_wing.bin ota_server/papillon_wing.bin
cp firmware_manifest.json ota_server/firmware_manifest.json
```

启动服务器：

```bash
cd /Users/huhonglin/Documents/PapillonLumi/papillon_wing
python3 -m http.server 8070 --bind 0.0.0.0 --directory ota_server
```

## 7. 备注

- `esp_https_ota` 对 `http://` URL 支持（Kconfig help 明确 "in development, HTTP"）；本次真机首测即验证此点。
- **降级防护在「小程序侧」**（server > device 才触发），蝴蝶 `esp_https_ota` 自身不校验版本——务必让小程序先读 `FW_VERSION` 再决定。
- 每次成功执行 `bash scripts/build_v6_0_2.sh` 都会生成新的 `version_code`、刷新
  `firmware_manifest.json` 并自动更新 `docs/FIRMWARE_RELEASES.md`；失败构建不会提交
  新版本号。
- 局域网服务器只提供 bin 下载，版本判新仍由小程序读取 manifest 后完成。
现在已经进入脚本的上传解析阶段，云端实际上传成功了；失败点是 CLI 在 JSON 前后混入了 `Preparing upload` 和成功提示，导致脚本把整段人类日志交给 `jq`，所以解析不到 `fileID`。我会把解析改成只读取 CLI 输出里的 JSON 对象，并先做一次最小验证。

Generating patch (35 lines) in


```

```
补丁已落在两个上传步骤，失败时仍会保留完整 CLI 输出便于诊断。接下来先做脚本语法检查，并用你这次的 CLI 输出形状验证提取逻辑，不会再次上传固件。

Ran terminal command:  bash -n scripts/upload_to_cloud.sh && printf '%s\n' '- Preparing upload...' '{' '  "data": {' '    "cloudPath": "ota-firmware/papillon_wing.bin"' '  }' '}' '✔ File upload successful!' | awk '/^[[:space:]]*\{/ { capturing=1 } capturing { print } capturing && /^[[:space:]]*\}[[:space:]]*$/ { closing_braces++ } capturing && closing_braces == 2 { exit }' | jq -r '.data.cloudPath'

语法检查和样例解析都通过，已正确提取出 `ota-firmware/papillon_wing.bin`。现在重新执行完整脚本，让它完成 manifest 写回和第二次上传；这会覆盖同名云存储文件，正是发布流程预期的行为。

Ran terminal command:  scripts/upload_to_cloud.sh

当前 VS Code 终端会话没有继承你刚才交互式 shell 里的 `TCB_ENV`，所以脚本又在参数校验处停止了，代码修复尚未被实际上传流程验证。下一次命令会显式带上该环境变量。

Ran terminal command:  export TCB_ENV=cloud1-d1g96ux6d1f8ebd63 && scripts/upload_to_cloud.sh

完整发布已成功：bin 和 manifest 都上传完成，manifest 也已写入 `binFileID`，本地 `ota_server` fallback 同步完成。最后我检查改动是否只有预期内容，确认没有空白或脚本格式问题。

Ran terminal command:  git diff --check

Ran terminal command:  git status --short

已修复 `upload_to_cloud.sh`：兼容 CloudBase CLI 在 JSON 前后输出进度日志的情况。

验证结果：

- bin 上传成功：`ota-firmware/papillon_wing.bin`
- manifest 上传成功：`ota-firmware/manifest.json`
- `binFileID` 已写入 manifest
- `ota_server` fallback 已同步
- `bash -n` 与 `git diff --check` 均通过

注意：不同终端不会共享 `TCB_ENV`，可使用：

```bash
export TCB_ENV=cloud1-d1g96ux6d1f8ebd63
scripts/upload_to_cloud.sh
```
