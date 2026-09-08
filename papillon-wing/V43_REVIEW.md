# Papillon Wing V43

## V43 scope

V43 is the OTA reliability / boot-validation maintenance release on top of V42.1.

### Changes

1. **Delayed OTA image confirmation**
   - Removed the unconditional `esp_ota_mark_app_valid_cancel_rollback()` call from the end of `app_main()`.
   - Added a dedicated `boot_validate` task.
   - If the running image is `ESP_OTA_IMG_PENDING_VERIFY`, the firmware waits 20 seconds before confirmation.
   - The validation checks core queues/event groups, required runtime task handles, and a minimum free-heap floor of 20 KiB.
   - HDC1080 health is logged but does not fail the boot because the sensor is optional.
   - A failed validation forces a reboot while the image is still pending verification, allowing the bootloader rollback mechanism to select the previous image.

2. **OTA security wording cleanup**
   - Kconfig documentation now describes HTTPS as the supported OTA transport.
   - The production configuration keeps plaintext HTTP OTA disabled.

## Build status

This patch was applied to the V42.1 source tree. A full ESP-IDF 6.0.2 build was not executed in this environment because the user's local ESP-IDF toolchain is not mounted here.

## Local validation

```bash
cd /Users/huhonglin/Documents/PapillonLumi/papillon-wing
. $HOME/.espressif/v6.0.2/esp-idf/export.sh
idf.py fullclean
idf.py build
```

For an OTA test, verify: normal boot -> 20 s validation -> `OTA image self-test passed; image marked valid`.
V43 已处理
1. OTA 延迟确认机制
删除 app_main() 末尾立即 esp_ota_mark_app_valid_cancel_rollback() 的做法。
新增 boot_validate 任务。
OTA 新固件启动后先等待 20 秒。
检查：
核心 Queue/EventGroup 是否正常
cmd/render/sensor/notify/idle/persistence 任务是否创建成功
Free Heap 是否 ≥ 20 KB
HDC1080 如果存在则记录健康状态，但不会因为传感器异常阻止启动
自检通过 → mark_app_valid
自检失败 → 主动 esp_restart()，让 Bootloader 有机会回滚到上一版固件。
这比 V42.1 的“启动到 app_main 末尾就立即确认”安全得多，尤其适合 OTA 远程升级。
2. OTA 文档同步
Kconfig 中 OTA 明确改为 HTTPS。
保持 V42.1 已完成的：
HTTP OTA 禁止
TLS CA Bundle
Flash Guard
PM OTA Lock
