# PAPILLON 电子蝴蝶固件发版日志

> 每次 `bash scripts/build_v6_0_2.sh` 成功出包后会自动插入一节；构建记录中的变更说明可再人工补充。
> `version_code` 单调递增,**OTA 判新唯一依据**。倒序排列,最新在上。

---

## 发版历史
### v1.2.0  (version_code = 4)  ·  2026-09-05

- **git:**    `393c82c9`
- **SHA256:** `27c3f7e9cb8cb7d084231a3b8a0e9a5184a10deae51cc65e2f0cf7fdc24bc3ee`
- **size:**   1296880 bytes
- **build:**  `2026-09-05T04:02:51Z` (UTC)

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---


### v1.2.0  (version_code = 2)  ·  2026-09-04

- **git:**    `393c82c9`
- **SHA256:** `6d45f3e9...`
- **size:**   1,241,024 bytes
- **build:**  `2026-09-04T05:07:35Z` (UTC)

**变更**

- 温湿度告警阈值: ≥30°C 珊瑚红 / ≥60%RH 薄荷蓝
- OTA 基础链路: 单 `ota_0` 槽 + factory 回滚保护
- FW_VERSION characteristic: 12 字节布局
- ESP-NOW 与 BLE 共存于 ESP32-C3 同一射频
