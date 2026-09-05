# PAPILLON 电子蝴蝶固件发版日志

> 每次 `bash scripts/build_v6_0_2.sh` 成功出包后会自动插入一节；构建记录中的变更说明可再人工补充。
> `version_code` 单调递增,**OTA 判新唯一依据**。倒序排列,最新在上。

---

## 发版历史
### v1.2.1  (version_code = 11)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `20be92cacade1037e86b6fa59d5b6980e3c4f34a03f0e9bdb9091c26a1de9269`
- **size:**   1296976 bytes
- **build:**  `2026-09-05T15:54:22Z` (UTC)

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.1  (version_code = 10)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `cd6cee4e92c14c6d4e3d0d773427201a3b7b2802828e7611b9efa928ed342b5c`
- **size:**   1296976 bytes
- **build:**  `2026-09-05T15:51:10Z` (UTC)

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.0  (version_code = 9)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `09a07e15cb2b252980636b08411d98a5b7a25ab6d68a764e76a66004b4359207`
- **size:**   1296976 bytes
- **build:**  `2026-09-05T15:33:32Z` (UTC)

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.0  (version_code = 8)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `3c7785bc1cd393ce7626ec029a8c06ab48dec68ea7ed22f9d00302985c6cb11e`
- **size:**   1296976 bytes
- **build:**  `2026-09-05T15:24:48Z` (UTC)

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.0  (version_code = 7)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `fdab7d0296151c700895da40b9b2cc59ced1a8b1020a051c9fb6b190070184a7`
- **size:**   1296976 bytes
- **build:**  `2026-09-05T15:23:51Z` (UTC)

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.0  (version_code = 6)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `a91f98f609f678a0220862707dc89fb2e7973efd57453cab74e0885147075d01`
- **size:**   1296880 bytes
- **build:**  `2026-09-05T15:03:10Z` (UTC)

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

### v1.2.0  (version_code = 5)  ·  2026-09-05

- **git:**    `ee6fd911`
- **SHA256:** `9f808cf470003965055dfd73dce5dc486d0cb6bcd2c1a98540ee3de8271377d6`
- **size:**   1296880 bytes
- **build:**  `2026-09-05T14:18:20Z` (UTC)

**变更**

- 自动生成的固件构建记录，详细变更请结合 git 提交查看。

---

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
