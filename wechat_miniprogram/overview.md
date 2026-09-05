# Wi-Fi 配置状态标识实现总览

## 需求
PAPILLON 电子蝴蝶小程序 OTA 区的 Wi-Fi 配置部分需要一个清晰的状态标识，让用户无需看串口日志即可知道设备联网配置进展。

## 架构结论（沿用 ARCHITECTURE.md v1）
- 保持「单页 BLE 控制」核心形态不变，快速上线路径不变（主包约 256 KB，远低于 2 MB 上限）。
- Wi-Fi 配置属于 ⑥ OTA 升级区，数据源为固件状态包第 15 字节的 4 个 `WIFI_STATUS` 位。

## 本轮改动
| 文件 | 改动 |
| --- | --- |
| `miniprogram/pages/index/index.js` | 新增 `buildWifiSteps()`：stage 0~3（未配置/已收到凭据/已保存/已联网）映射为三步 stepper，节点四态 todo/active/done/error；接入 `buildOtaViewState` 与 `createDefaultOtaState`（字段 `ota.wifiSteps`） |
| `miniprogram/pages/index/index.wxml` | 旧 `ota-netstatus` 单行状态替换为 `wifi-config-status` 状态卡：标题 + 状态 Pill + 三步进度标识 |
| `miniprogram/pages/index/index.wxss` | 删除旧 `ota-netstatus` 样式；新增 stepper 样式（active 琥珀脉冲动画、done 白色对勾、error 红色感叹号、连线 done/active/todo 三色） |
| `ARCHITECTURE.md` | §4.2 第 5 条补充实现记录 |

## 状态标识五态
1. 未配置：三个灰点
2. 已收到凭据：①绿勾 → ②琥珀脉冲（进行中）→ ③灰
3. 凭据已保存：①②绿勾 → ③琥珀脉冲
4. 已联网：三步全绿勾 + 绿色 Pill「已联网，凭据已保存」
5. 失败：失败步骤红色感叹号 + 红色 Pill（凭据无效→①，保存失败→②，连接失败→③）

## 验证
- `node --check` 语法通过；旧样式无残留引用。
- 待真机验证：连接设备后 OTA 区显示 stepper；故意输错密码观察 error 态；升级成功后三步全绿。

## 后续
- v2：Wi-Fi 凭据仍不落 storage、不埋点（隐私合规，已遵守）。
- 可考虑把 stepper 抽成自定义组件供「设备列表」复用。
