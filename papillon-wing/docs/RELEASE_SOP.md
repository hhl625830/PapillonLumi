# PAPILLON 电子蝴蝶 · 构建 / 发布 / 升级 Runbook

面向手工操作，每一步都给了**可复制的命令**和**预期输出**。
所有命令在仓库根目录 `~/Documents/PapillonLumi/papillon-wing` 下执行。

---

## 0. 五步总览

| # | 做什么 | 命令 | 可逆性 |
|---|---|---|---|
| 1 | 出发布件 | `bash scripts/build_v6_0_2.sh --release` | 可逆（仅在**未上传**时可退号重做） |
| 2 | 刷进设备 | `bash scripts/flash_v6_0_2.sh <串口>` | 可逆（重刷即可） |
| 3 | 上传云端 | `bash scripts/upload_to_cloud.sh` | **不可逆**（一经上传，回滚只能发更高版本号） |
| 4 | 小程序触发升级 | App 内操作（见 §5） | — |
| 5 | 验证 | 串口日志 + 小程序版本显示（见 §6） | — |

### 三个脚本各管什么（别混）

| 脚本 | 动作 | 它**不**做 |
|---|---|---|
| `build_v6_0_2.sh [--release]` | 编译出镜像；`--release` 额外占一个发布号、归档发布对、登记日志 | 不碰设备、不碰云端 |
| `flash_v6_0_2.sh <串口>` | 把**当前** `build_v6_0_2/papillon-wing.bin` 写进设备 | 不构建、不上传 |
| `upload_to_cloud.sh` | 把**归档发布对**推到云存储，供 OTA 分发 | 不构建、不刷机 |

**只有第 3 步是"对外发布"。** 第 1 步里的 `--release` 是"占号 + 出件"，不是"已发布"——
它的可逆性（未上传时可退号重做）正说明这一点。术语上把它读作**"出发布件"**最不容易误解。

**顺序不能换。** 先刷机再上传，才能保证"你在设备上亲手验证过的字节"就是"推送给用户的字节"。
第 2 步不做也能上传（脚本不强制），但那样你就是在发布一份没在真机上跑过的镜像。

**只想本地验证、不打算推送**：跑 §3.1 的普通构建 + §4 刷机即可，跳过 §5 上传。
普通构建不消耗发布号、也不写发版日志，随便刷。

---

## 1. 前置条件

### 1.1 工具链

| 依赖 | 检查命令 | 说明 |
|---|---|---|
| ESP-IDF v6.0.2 | `ls ../scripts/_idf_env.sh` | 由 `build_v6_0_2.sh` 自动 source，无需手动 export |
| python + pyserial | 见下 | 只看串口时需要 |
| `tcb` CLI | `tcb --version` | 期望 `CloudBase CLI 3.x` |
| tcb 登录态 | `tcb env list` | **最容易卡住的一步**，见 1.3 |
| 串口设备 | `ls /dev/cu.usb*` | 例如 `/dev/cu.usbmodem3101` |

看串口日志要用 **IDF 自带的 python**（它有 pyserial，系统 python3 通常没有）：

```sh
ls ~/.espressif/python_env/idf6.0_py3.14_env/bin/python
```

### 1.2 云端环境 ID

**唯一真相源是仓库根的 `cloud_env.conf`**，里面只有四个值：

| 变量 | 含义 |
|---|---|
| `TCB_ENV_ID` | 云开发环境 ID |
| `STORAGE_TENANT_ID` | 云存储租户前缀（`cloud://` fileID 的命名空间） |
| `OTA_HOST_SUFFIX` | 云函数 HTTP 触发域名后缀（区域相关） |
| `CLOUD_FUNCTION` | OTA 分发云函数名 |

固件的 OTA URL 由其中的 `papillon_ota_url()` 派生，**别再手写整条 URL**。
`upload_to_cloud.sh` 也直接从它读环境 ID，不需要 export。

**为什么还需要"检查"而不是纯派生**：这个 ID 的消费方横跨两个 git 仓库、两种语言、
两种部署单元——固件是编译期烧进设备的，云函数部署在云端读不到本仓库的文件，
它那两行只能硬编码。能做的就是把它纳入校验：

```sh
bash scripts/check_cloud_env.sh          # 检查 4 处是否一致
bash scripts/check_cloud_env.sh --fix    # 自动修正本地能改的
```

| 校验位置 | 能否 `--fix` | 改完还需要 |
|---|---|---|
| `sdkconfig` → `CONFIG_PAPILLON_OTA_URL` | ✅ | 重新构建 + 串口重刷（会 reconfigure） |
| `sdkconfig.defaults` → 同上 | ✅ | 无 |
| 云函数 `DEFAULT_ENV_ID` | ✅ | 重新部署云函数 |
| 云函数 `DEFAULT_STORAGE_TENANT_ID` | ✅ | 重新部署云函数 |

`build_v6_0_2.sh` 每次构建前也会跑一次这个检查，不一致时打 WARNING（**不中止构建**，
因为临时改 `sdkconfig` 做对比实验是合理的）。

> 漏改这个 ID 的症状极其隐蔽：**设备一切正常，但永远收不到 OTA** ——
> 因为它在轮询另一个云环境，而串口只会说"下载失败"。

### 1.3 登录（每次换机器/过期都要做）

```sh
tcb login
tcb env list
```

`tcb env list` 期望看到：

```
Using the global default environment: cloud1-d1g96ux6d1f8ebd63
```

如果看到的是：

```
✖ No valid identity information, please use cloudbase login to login
```

就说明没登录 —— `upload_to_cloud.sh` 会在 `tcb env use` 这一步失败。

---

## 2. 开工前必须理解的两件事

不懂这两条，下面的步骤一定会踩坑。

### 2.1 两个计数器：`build` 和 `version_code`

| 计数器 | 存在哪 | 什么时候 +1 | 编译进固件的位置 | 谁比较它 |
|---|---|---|---|---|
| `build` | `firmware_build_number`（**不进 git**） | **每次构建** | FW_VERSION 第 `[7..8]` 字节 | 没人，纯诊断 |
| `version_code` | `firmware_version_code`（**进 git**） | **只在 `--release`** | FW_VERSION 第 `[0..3]` 字节 | OTA 判新的唯一依据 |

**为什么必须分开。** 设备上报的 `version_code` 会和云端 manifest 的 `version_code` 比大小。如果它随每次构建增长，那么一台刷了验证版的设备上报 N，而云端停在 ≤N：

| 时刻 | 云端 manifest | 设备上报 | 小程序判定 |
|---|---|---|---|
| 刷了验证版 N | 67 | N | `N > 67` → 显示"新版" |
| 发布 67 | 67 | N | 不提示升级 |
| 发布 N | N | N | `N > N` 为假 → 不提示升级 |

**这台设备从此静默地收不到 OTA**，而且没有任何提示。所以：

- 平时开发、验证、反复烧板子 → 用**普通构建**，`version_code` 不动
- 只有真要推给用户时 → 用 `--release`

### 2.2 发布是不可变的

- 云端固件文件名带发布号：`ota-firmware/papillon-wing-<version_code>.bin`
- **不要删云端的旧 bin**——可能还有设备持着旧 manifest 在下载
- 本地发布产物是**一对归档文件**，由 `--release` 冻结：

  | 归档文件 | 内容 |
  |---|---|
  | `build_v6_0_2/papillon-wing-<version_code>.bin` | 当时的确切镜像字节 |
  | `firmware_manifest-<version_code>.json` | 当时的元数据（sha256 / size / version_code） |

  **为什么必须成对归档**：`build_v6_0_2/papillon-wing.bin` 和
  `firmware_manifest.json` 每次构建都会被原地重写。发布之后只要再构建一次
  （哪怕只是验证），两边就都变了——镜像字节没了，元数据也不再描述这个发布号。
  归档对是唯一能重建"这次发布到底是什么"的东西。

- `upload_to_cloud.sh` 会**优先使用归档对**，并在上传前自证
  「归档 bin 的 sha256 == 归档 manifest 的 sha256」，不符直接拒传
- 同一个 commit 反复发布会自动折叠成发版日志里的一条

---

## 3. 步骤 1：构建

### 3.1 先确认工作量

```sh
git status --short -- .
```

有未提交改动也能发布，但 manifest 里会记 `"git_dirty": true`，构建时也会警告：

```
WARNING: working tree is dirty — publishing uncommitted code as 1.4.0
```

**含义**：这份固件无法从 git 重建（`git_sha` 对不回真实代码），出问题只能靠 sha256 匹二进制。
**建议先提交再发布**，尤其是要对外发布的版本。

### 3.2 发布构建

```sh
bash scripts/build_v6_0_2.sh --release
```

预期输出（关键五行）：

```
firmware version: 1.4.0 (RELEASE version_code 68, build 75, git 516e8955)
manifest: .../firmware_manifest.json (version_code=68, build=75, sha256=705534bb…)
release artifacts archived: build_v6_0_2/papillon-wing-68.bin + firmware_manifest-68.json
release log: .../docs/FIRMWARE_RELEASES.md (version_code=68, build=75)
已合并 1 条 → 12 条（git 已覆盖该文件，未写备份）
```

注意 `release artifacts archived` 这一行——**没有它就不是一次完整发布**（缺归档意味着
下次构建后这个版本无法重建）。

**检查点**：

```sh
cat firmware_version_code                              # 期望 = manifest 里的 version_code
jq -r '.version_code, .build, .sha256' firmware_manifest.json
ls -la build_v6_0_2/papillon-wing-*.bin firmware_manifest-*.json   # 归档对
```

**归档 bin 与归档 manifest 的 sha256 必须一致**（upload 前也会自动再验一次）：

```sh
shasum -a 256 build_v6_0_2/papillon-wing-68.bin | cut -c1-16
jq -r .sha256 firmware_manifest-68.json | cut -c1-16
```

两个值不同 → 归档对是坏的，不要上传，重新 `--release`（仅限未上传过）。

### 3.3 只想快速验证、不发布

```sh
bash scripts/build_v6_0_2.sh
```

预期：

```
firmware version: 1.4.0 (verification build 74, reports version_code 68)
  -> version_code unchanged; not a release. To publish: ... --release
```

`version_code` 保持不变，发版日志一行不动。

### 3.4 发布号撞了怎么办（**仅限未上传**）

如果发现刚 `--release` 的版本有问题，且**还没执行 §4 上传**，可以把号退回去重做：

```sh
printf 67 > firmware_version_code     # 退回上一个发布号
bash scripts/build_v6_0_2.sh --release # 重新发布同一个号，build 号继续增长
```

发版日志那条的元数据会被自动更新（保留最新 build 的 sha256）。
**一旦上传过，这条路就断了**，只能发布下一个号。

---

## 4. 步骤 2：刷机

```sh
bash scripts/flash_v6_0_2.sh /dev/cu.usbmodem3101
```

预期结尾：

```
Wrote 1382976 bytes (873916 compressed) at 0x00010000 in 4.7 seconds
Verifying written data...
Hash of data verified.
Hard resetting via RTS pin...
Done
```

`Wrote N bytes` 必须与 §3 检查点的 size 一致。

### 立刻看启动日志（推荐）

```sh
~/.espressif/python_env/idf6.0_py3.14_env/bin/python scripts/serial_log.py --reset
```

`--reset` 会先脉冲一次复位再抓，否则启动日志（最有价值的部分）在 1 秒内就滚过去了。

**启动日志里应该没有的**：

| 现象 | 含义 |
|---|---|
| `E (xxx) task_wdt: esp_task_wdt_reset(...): task not found` | build 73 之前的老问题，升级固件即可 |
| `assert failed` / `Guru Meditation` / `abort()` | 真故障，别上传，先查 |

**启动日志里正常会有的**（不用紧张）：

```
I (475) papillon_app: PAPILLON BLE phone debug firmware starting
I (485) papillon_app: firmware 1.4.0 version_code=68 build=74 release=no git 516e8955 built 2026-09-16T01:47:25Z
I (515) papillon_app: running from partition ota_0 (0x10000, 2031616 B)
I (735) sun_sched: loaded sun schedule sr=05:43 ss=18:06 clock=yes (stale until phone reconnects)
I (745) daynight: night schedule on: predawn=60 min, quiet=60 min, predawn cap=96, deep sleep=no
I (845) papillon_fx: environment alert start: temperature
```

**第二行就是版本核对点**，刷完机第一眼看它：

| 字段 | 怎么读 |
|---|---|
| `version_code` | 必须等于你刚发布/上传的那个号 |
| `release` | `yes` = 这份镜像出自 `--release`；`no` = 验证构建 |
| `build` | 构建序号，用于对回构建日志；比 `version_code` 大是正常的 |
| `git` / `built` | 源码版本与构建时刻 |

`release=no` 却仍显示 `version_code=68` 是**正确行为**——验证构建沿用了上一个发布号。
这也是为什么必须靠 `release` 字段区分两者：光看 `version_code` 分不出来。

其余几行的含义：

- `running from partition ota_0` 正常；OTA 成功后会在 `ota_0` / `ota_1` 之间轮换
- `clock=yes (stale until phone reconnects)` 正常，时钟会在小程序连接时校准
- `environment alert start: temperature` 是室内温度超过 30°C 阈值，属于环境状态不是 bug

---

## 5. 步骤 3：上传云端

```sh
bash scripts/upload_to_cloud.sh
```

环境 ID 从 `cloud_env.conf` 自动读取，**不需要 export**。要临时切到别的环境才用
`TCB_ENV=<env-id> bash scripts/upload_to_cloud.sh`。

可选变量：

| 变量 | 默认 | 用途 |
|---|---|---|
| `TCB_PATH` | `cloud_env.conf` 的 `OTA_STORAGE_PATH` | 云存储目录 |
| `RELEASE_NOTES` | 空 | **用户在小程序里看到的发版说明**，写进 manifest |
| `FORCE_UPDATE` | `false` | `true` 时即使版本号相同也提示升级 |
| `BINARY_FILE` | `build_v6_0_2/papillon-wing.bin` | 仅在找不到归档时才用 |

带发版说明的写法：

```sh
RELEASE_NOTES="修复日出灯效不可见；发布号与构建号分离" bash scripts/upload_to_cloud.sh
```

预期输出：

```
ℹ️  使用归档 manifest firmware_manifest-68.json（firmware_manifest.json 已被后续构建改写）
🔍 校验 firmware_manifest.json 字段...
  version_name=1.4.0  version_code=68  size=1383184B
  sha256=705534bb1a19c22c...
  ✅ 本地 sha256 与 manifest 一致
📦 上传 bin 到 cloud://<env>/ota-firmware/papillon-wing-68.bin ...
  ✅ fileID: cloud://...
📝 补 binFileID 到 manifest ...
📦 上传 manifest 到 cloud://<env>/ota-firmware/manifest.json ...
  ✅ fileID: cloud://...
✅ 发版完成
```

第一行是提示不是错误：说明 `firmware_manifest.json` 被后续构建改写过了，
脚本自动改用 `--release` 冻结的 `firmware_manifest-68.json`。**这正是归档对存在的意义。**

**两个拒绝上传的情况**（脚本会主动拦住，这是故意的）：

| 报错 | 原因 | 处理 |
|---|---|---|
| `❌ 待上传的 bin 与 manifest 不符，拒绝上传` | 发布后又跑了一次普通构建，把 `.bin` 覆盖了 | 重新 `--release`（若未上传过） |
| `❌ manifest 缺字段: ...` | manifest 不完整 | 重新构建 |
| `❌ 云开发环境 ID 未确定` | `cloud_env.conf` 里没有 `TCB_ENV_ID`，也没 export | 补上 `cloud_env.conf`，或 `TCB_ENV=<id>` 临时传 |

### 上传后建议顺手做的事

```sh
# 小程序侧的云端缓存是 24h，若要让改动立刻生效，在小程序里下拉刷新 / 重连设备
```

---

## 6. 步骤 4：小程序触发升级

设备侧**不主动拉取**。整条链路是：

```
小程序 拉云端 manifest（24h 缓存）→ 与设备上报的 version_code 比大小
   → 显示「有新版本」→ 用户点 update → 发 BLE 0x19 START_OTA
   → 设备用编译期 CONFIG_PAPILLON_OTA_URL 自行下载安装 → 重启
```

### 操作路径

1. 小程序连接电子蝴蝶（01 封面页扫描连接）
2. **确保 Wi-Fi 凭据已下发过一次**
   - 08 DEVICE 页 → Wi-Fi 配置 → 填 SSID / 密码 → 提交
   - 设备只在升级时临时连 Wi-Fi，升级/失败后自动断开
   - 若未配过，OTA 页会显示「尚未连接 Wi-Fi · 先去配置 ›」
3. 找到 **「OTA固件升级」** 段落 → 点标题展开
4. 核对「当前固件版本」和「最新固件版本」→ 点 **update** 按钮
5. 观察进度条；完成后设备重启，小程序会自动重连并显示新版本

### 如果段落显示「当前固件未开放 OTA 通道」

说明设备上的固件太老（协议版本 < 3），不支持 OTA。只能串口重刷一次。

---

## 7. 步骤 5：验证

### 7.1 设备侧

```sh
~/.espressif/python_env/idf6.0_py3.14_env/bin/python scripts/serial_log.py -t 60
```

升级过程中应该能看到（`CONFIG_PAPILLON_OTA_VERIFY_SHA256=y` 时）：

```
I (xxx) papillon_ota: fetching release manifest from https://.../getFirmwareUrl
I (xxx) papillon_ota: manifest digest armed: d126e40b… (download url from manifest)
I (xxx) papillon_ota: starting OTA download from https://...
I (xxx) papillon_ota: HTTP download progress: 131072 B
...
I (xxx) papillon_ota: sha256 verified against manifest (1382976 B)
I (xxx) papillon_ota: OTA complete (...), restarting into new firmware
```

**关键那一行是 `sha256 verified against manifest`**。出现它就说明发布链路端到端可信。

设备重启后，启动日志第二行会变成新版本，这是 OTA 成功的最终证据：

```
I (485) papillon_app: firmware 1.4.0 version_code=69 build=75 release=yes git ... built ...
```

`version_code` 必须是你刚上传的那个号（**变大了**），`release=yes` 说明云端给的就是发布构件。

### 7.2 小程序侧

升级完成后，OTA 段落里的「当前固件版本」应该等于「最新固件版本」，徽章从"有新版本"回到"已是最新"。

---

## 8. 故障排查

| 现象 | 原因 | 处理 |
|---|---|---|
| `tcb env use` 失败 / `No valid identity information` | 未登录 | `tcb login` |
| upload 卡在 `上传 bin` 无输出 | 网络慢或云存储限流 | 等待；重试 |
| `❌ 待上传的 bin 与 manifest 不符` | 归档对本身不一致（bin 与 manifest 不是同一次发布） | 删掉该发布号的归档对，重新 `--release`（仅限未上传过） |
| 小程序显示设备是「新版」却收不到升级 | 设备上报的 `version_code` ≥ 云端 | 云端发布 ≥ 该号；根因见 §2.1 |
| 设备一直提示有新版本 | 固件 `version_code = 0`（裸 `idf.py build` 产出） | 用 `build_v6_0_2.sh` 构建并重刷 |
| OTA 报 `sha256 MISMATCH` + `boot reverted to ota_0` | 云端 bin 与 manifest 不一致 | 重新上传；检查是否有人手改过云存储 |
| OTA 无 `sha256` 相关日志 | 校验被关掉或 manifest 拉取失败 | 查 `CONFIG_PAPILLON_OTA_VERIFY_SHA256`，看是否有 `manifest fetch failed` |
| 小程序显示「OTA 失败 · 设备未就绪」，进度条停在中途 | 固件回了 **ACK 0x05 (`NOT_READY`)**，即它自己拒绝升级。最常见原因：那台设备的固件是**没有配 OTA 端点**的老版本（`CONFIG_PAPILLON_OTA_URL` 为空，2026-09 中旬之前的构建都是） | **串口刷一次**。OTA 救不了"还没有 OTA 端点的固件"——这是自举问题 |
| 进度条百分比看着像下载进度 | 它是小程序的**阶段估算**（`session.otaProgress`），固件**不上报** OTA 进度。想看真实进度只能看串口的 `HTTP download progress: N B` | 别用百分比判断"下载到哪一步失败了" |
| 当前固件版本显示 `1.2.1.19` 这类老版本 | 设备跑的是旧固件（`.19` 是它的 `version_code`）。与"最新固件版本"差得远就别指望 OTA 一步到位 | 先串口刷到当前版本，之后才谈 OTA |
| OTA 整体失败 | 网络 / Wi-Fi 凭据 / 电池 | 看串口 `papillon_ota` 的错误行；低电会被主动拒绝 |
| 串口无任何输出 | 端口错 / 被 `idf.py monitor` 占用 / 波特率 | `ls /dev/cu.usb*`；关掉别的串口工具；115200 |
| `task_wdt: task not found` | build 73 之前的老固件 | 升级到 build 73+ |
| 发版日志里出现重复条目 | 手动编辑过日志 | `python3 scripts/merge_release_log.py --write` |

### 应急：关掉 OTA 的 sha256 校验

如果怀疑是校验逻辑导致升级失败，可以临时关掉来定位（**这只是排障手段，不要长期关**）：

```sh
# idf.py menuconfig → Papillon Configuration → OTA → 取消 Verify ... sha256
# 或直接改 sdkconfig：
# CONFIG_PAPILLON_OTA_VERIFY_SHA256=n
bash scripts/build_v6_0_2.sh --release
```

校验策略是"拿不到 digest 就放行"，所以理论上它不会阻塞升级；真机上失效先怀疑这个。

---

## 9. 回滚

| 想回滚什么 | 怎么做 |
|---|---|
| 设备上的固件 | 串口重刷任意版本：`bash scripts/flash_v6_0_2.sh <串口>` |
| 云端已发布的固件 | **不能撤回**。只能发布更高版本号修复（`--release` 得到 +1 的号） |
| 小程序行为 | 老小程序不认 BIT7 休眠位，行为与改动前一致，可以直接回退小程序版本 |
| NVS 里的状态 | `idf.py -p <串口> erase-flash`（会清掉 Wi-Fi 凭据、校准值、太阳时刻、时钟） |

**注意回滚的不对称性**：只退小程序是安全的；只退固件不安全（新固件已经上报了新的 `version_code`，老云端逻辑可能有别的假设）。最稳的是两端一起退，或往前发布修复版。

---

## 10. 命令速查

```sh
# --- 完整发布流程（按顺序，就是 §3→§5 三步） ---
bash scripts/build_v6_0_2.sh --release              # ① 出发布件：version_code +1、归档对、登记日志
bash scripts/flash_v6_0_2.sh /dev/cu.usbmodem3101   # ② 刷进设备（刷的就是①那份，不是另编的）
~/.espressif/python_env/idf6.0_py3.14_env/bin/python scripts/serial_log.py --reset
                                                    #    看启动日志：version_code 对不对、release=yes
bash scripts/upload_to_cloud.sh                     # ③ 对外发布（环境 ID 自动读 cloud_env.conf）

# --- 单命令参考 ---
# 构建
bash scripts/build_v6_0_2.sh                        # 验证构建，不消耗发布号
bash scripts/build_v6_0_2.sh --release              # 出发布件，version_code +1（≠ 已经发布）

# --- 检查 ---
cat firmware_version_code                         # 当前发布号
cat firmware_build_number                         # 当前构建号
jq -r '.version_code,.build,.sha256' firmware_manifest.json
ls -la build_v6_0_2/papillon-wing-*.bin           # 归档的发布构件

# --- 刷机 + 看日志 ---
bash scripts/flash_v6_0_2.sh /dev/cu.usbmodem3101
~/.espressif/python_env/idf6.0_py3.14_env/bin/python scripts/serial_log.py --reset

# --- 上传 ---
bash scripts/upload_to_cloud.sh                                     # 环境 ID 自动读
RELEASE_NOTES="..." bash scripts/upload_to_cloud.sh                 # 带发版说明
TCB_ENV=<other-env> bash scripts/upload_to_cloud.sh                 # 临时切环境

# --- 云环境一致性 ---
bash scripts/check_cloud_env.sh          # 检查 4 处是否一致
bash scripts/check_cloud_env.sh --fix    # 自动修正（改完需重构建 + 重部署云函数）

# --- 维护 ---
python3 scripts/merge_release_log.py              # 干跑：检查发版日志重复
python3 scripts/merge_release_log.py --write      # 折叠重复条目
```

---

## 11. 相关文档

| 文档 | 内容 |
|---|---|
| `docs/FIRMWARE_RELEASES.md` | 发版历史 + 两个计数器的完整说明 |
| `docs/DAYNIGHT_V45_MINIPROGRAM_ALIGN.md` | 昼夜作息的小程序对齐协议 |
| `docs/ARCH_V44_FIRMWARE_DESIGN.md` | 固件架构与实时性预算 |
| `scripts/build_v6_0_2.sh` 头部注释 | 双计数器语义的权威定义 |
| `scripts/upload_to_cloud.sh` 头部注释 | 不可变发布的原因 |
| `main/papillon_ota.c` 头部注释 | OTA 完整性校验的策略与取舍 |

---

## 12. 已知缺口 / 待办

| # | 缺口 | 影响 | 建议修法 |
|---|---|---|---|
| 1 | 云端 manifest 有 24h 缓存 | 上传后小程序不一定立刻看到新版本 | 重连设备或下拉刷新；必要时清理小程序缓存 |
| 2 | `CONFIG_PAPILLON_OTA_URL` 是编译期常量 | 换云环境必须重新构建 + 串口重刷，OTA 无法自更新分发地址 | 长期解法是 secure boot + 签名镜像；当前"写死 URL + TLS CA bundle + sha256 校验"已是合理组合 |
| 3 | 发布时工作区常是 dirty | 发布产物无法从 git 重建，`git_sha` 不可信 | 发布前先提交；manifest 的 `git_dirty` 字段可用于事后甄别 |
| 4 | 云端旧 bin 从不清理 | 云存储随发布累积（约 1.3 MB/次） | **故意如此**——可能仍有设备持旧 manifest 在下载。不要自动清理 |
