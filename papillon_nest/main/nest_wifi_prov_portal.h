#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Owns the captive-portal HTTP server and the raw-UDP DNS responder. The
 * returned HTTPD handle reference is passed to network_provisioning so its
 * /proto-* POST endpoints share this server instead of starting another one. */
esp_err_t nest_wifi_prov_portal_start(void);
void nest_wifi_prov_portal_stop(void);
void nest_wifi_prov_portal_set_active(bool active);
void *nest_wifi_prov_portal_httpd_handle_ref(void);

/* A web submission holds the successful teardown just long enough for the
 * browser to receive its success page. Official protocomm submissions do not. */
bool nest_wifi_prov_portal_finish_ready(void);
void nest_wifi_prov_portal_note_protocomm_submission(void);

#ifdef __cplusplus
}
#endif
