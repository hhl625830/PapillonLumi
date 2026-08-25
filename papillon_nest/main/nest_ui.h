#pragma once

#include "nest_device_store.h"

#ifdef __cplusplus
extern "C" {
#endif

void nest_ui_init(void);
void nest_ui_show_boot(void);
void nest_ui_show_device_snapshot(void);
void nest_ui_on_device_updated(const nest_device_t *device);

#ifdef __cplusplus
}
#endif
