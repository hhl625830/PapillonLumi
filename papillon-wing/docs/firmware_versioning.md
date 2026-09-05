# 固件版本方案与 OTA 比对契约

> 目的：每次构建自动生成一个**单调递增**的固件版本号（version_code），嵌入蝴蝶固件，
> 并通过 BLE 上报给小程序；同时产出 `firmware_manifest.json` 供 OTA 服务器 / 小程序后端
> 下发与判新。这样小程序就能可靠判断「服务器上是否有更新的固件」。

## 1. 两个版本维度

| 维度 | 来源 | 用途 |
| --- | --- | --- |
| **version_code（uint32，单调递增）** | 构建计数器 `firmware_build_number`，每次构建 +1 | **OTA 判新唯一依据**，小程序做大小比较 |
| **version_name（语义版本 `major.minor.patch`）** | Kconfig `PAPILLON_FIRMWARE_VERSION_*`，人工在发版时改 | 给人看的展示版本 |

> 设计要点：OTA 比对只认 `version_code`。语义版本只是展示，不参与比较——
> 这样即使只改了一行代码、语义版本没动，每次出包也都有唯一可比较的编号，
> 不会出现「两个不同固件版本号相同」导致小程序误判不升级。

## 2. 构建流程（scripts/build_v6_0_2.sh）

1. 读取 `firmware_build_number`（缺省为 0），`+1` 后原子写回。
2. 读取 `sdkconfig` 中的语义版本，结合 git short-sha、UTC 时间，生成
   `main/firmware_version.h`（被 `.gitignore` 忽略，**不要手改**）：
   ```c
   #define PAPILLON_FW_BUILD        1234      // = version_code
   #define PAPILLON_FW_BUILD_STR    "1234"
   #define PAPILLON_FW_GIT_SHA      "a1b2c3d4"
   #define PAPILLON_FW_BUILD_DATE   "2026-09-04T12:54:53Z"
   #define PAPILLON_FW_VERSION_NAME "1.2.1"
   ```
3. 调用 `idf.py` 编译；`papillon_ble.c` 通过 `__has_include` 引入该头，把
   `PAPILLON_FW_BUILD` 编进 `FW_VERSION` 特征。
4. 编译成功后计算 `build_v6_0_2/papillon-wing.bin` 的 **SHA-256 + 大小**，写出
   `firmware_manifest.json`（见第 4 节），并在 `docs/FIRMWARE_RELEASES.md`
   顶部自动插入发版记录。

> 直接 `idf.py build`（绕过脚本）也能编，只是 `PAPILLON_FW_BUILD` 兜底为 0。
> 出包请务必走 `scripts/build_v6_0_2.sh`。

## 3. BLE 上报（FW_VERSION 特征）

| 项 | 值 |
| --- | --- |
| UUID | `9f7d0007-3d5a-4f6b-9f8d-8b6f3a2c0001` |
| 属性 | READ（只读） |
| 包长 | 12 字节 |

字节布局（小端）：

| 偏移 | 长度 | 字段 |
| --- | --- | --- |
| 0..3 | 4 | `version_code` uint32 LE |
| 4 | 1 | major |
| 5 | 1 | minor |
| 6 | 1 | patch |
| 7..8 | 2 | build uint16 LE（= version_code 低 16 位） |
| 9..11 | 3 | 保留（0） |

小程序连上后读该特征即可得到 `version_code`，与服务器 manifest 比对。

## 4. OTA 服务器 manifest（firmware_manifest.json）

构建产物，字段含义：

```json
{
  "product": "papillon-wing",
  "version_code": 1234,          // 必须 == 固件内 version_code
   "version_name": "1.2.1",
  "build": 1234,
  "git_sha": "a1b2c3d4",
  "build_date": "2026-09-04T12:54:53Z",
  "firmware_bin": "build_v6_0_2/papillon-wing.bin",
  "size_bytes": 1240880,
  "sha256": "<bin sha256>",
  "ota_url": ""                  // 来自 sdkconfig 的 PAPILLON_OTA_URL
}
```

## 5. 小程序侧 OTA 决策契约（建议实现）

```
device_vc  = 读 FW_VERSION 特征 -> version_code
server_vc  = 拉取 manifest.version_code

if server_vc > device_vc:
    1) 若 ota_url 非空: 写 WIFI_CRED(SSID\0PASSWORD) -> 发 START_OTA(0x19)
       蝴蝶自行从 ota_url 下载并重启
    2) 升级后重新读 FW_VERSION，确认 version_code 已变大，闭环
else:
    无需升级
```

注意：
- **降级保护在小程序侧**：蝴蝶 `esp_https_ota` 本身不校验版本，只有 server_vc > device_vc 才触发，
  避免把设备刷回旧版。
- `ota_url` 必须在 `sdkconfig` 里配置（Kconfig `PAPILLON_OTA_URL`），否则蝴蝶会拒绝 START_OTA。
- 若需强制指定版本号：改 `firmware_build_number` 文本内容即可（如 `echo 200 > firmware_build_number`），
  下次构建会用该值 +1 作为新 version_code。

## 6. 发版操作清单

1. 改 `sdkconfig` / `Kconfig.projbuild` 的 `PAPILLON_FIRMWARE_VERSION_*` 到目标语义版本。
2. （可选）`idf.py reconfigure` 使宏生效。
3. `bash scripts/build_v6_0_2.sh` 出包。
4. 检查并补充 `docs/FIRMWARE_RELEASES.md` 中自动生成记录的变更说明。
5. 把 `papillon-wing.bin` 上传到 `PAPILLON_OTA_URL` 指向的位置，并发布对应 `firmware_manifest.json`。
6. 小程序侧按第 5 节逻辑拉 manifest 判新。

## 7. 正式发布到微信云开发

### 7.1 最新固件在哪里

构建成功后的最新固件位于：

```text
build_v6_0_2/papillon-wing.bin
```

同一次构建生成的 `firmware_manifest.json` 必须与这个 bin 一起发布，不能使用旧
manifest。发布前检查：

```bash
cat firmware_manifest.json
shasum -a 256 build_v6_0_2/papillon-wing.bin
```

`manifest.sha256` 必须等于 bin 的 SHA-256，`manifest.size_bytes` 必须等于文件大小。

### 7.2 上传到微信云存储

项目提供 `scripts/upload_to_cloud.sh`，默认上传到以下固定路径：

```text
ota-firmware/papillon-wing.bin
ota-firmware/manifest.json
```

首次使用准备 CloudBase CLI 并登录：

```bash
npm install -g @cloudbase/cli
tcb login
```

设置云开发环境 ID 后上传：

```bash
export TCB_ENV="你的云开发环境ID"
export RELEASE_NOTES="本次版本变更说明"
bash scripts/upload_to_cloud.sh
```

脚本会上传 bin，获取 `binFileID`，把它写回 manifest，再上传最终 manifest。它也会
把文件复制到 `ota_server/`，用于本地测试。正式发布不能只上传 bin，必须同时更新
manifest。

### 7.3 小程序和设备的判断流程

小程序连接设备后读取 `FW_VERSION`，得到 `device_version_code`，再调用
`getFirmwareUrl` 云函数查询 manifest。只有满足下面条件才触发升级：

```text
server_version_code > device_version_code
```

触发时按顺序执行：

1. 写入 `WIFI_CRED`：`[总长度][SSID\0PASSWORD]`，必要时分片。
2. 写入 `COMMAND`：单字节 `0x19`（`START_OTA`）。
3. 等待设备连 Wi-Fi、下载 bin、校验并重启。
4. 重新连接并读取 `FW_VERSION`，确认版本号已变大。

### 7.4 当前云端链路限制

当前固件中的 `esp_https_ota()` 会把 `CONFIG_PAPILLON_OTA_URL` 当作**直接返回
bin 文件的 URL**，不会解析 JSON。当前 `wechat_miniprogram/cloudfunctions/
getFirmwareUrl` 返回的是 JSON：其中 `url` 字段才是临时 bin 下载地址。

因此，当前状态下：

- 局域网 HTTP OTA 流程可以直接使用。
- 仅把 `CONFIG_PAPILLON_OTA_URL` 指向当前 `getFirmwareUrl` 云函数，不能直接完成 OTA，
   因为设备收到的是 JSON 而不是固件镜像。
- 正式云端 OTA 需要二选一：让云函数对设备请求返回二进制重定向，或修改固件先请求
   云函数 JSON、取出 `url` 后再调用 OTA 下载。

在上述云端链路修正前，生产设备应先通过串口烧录包含正确 OTA 地址的基础固件，
再进行真机 OTA 验证。
