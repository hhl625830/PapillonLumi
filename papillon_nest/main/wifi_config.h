#pragma once

#if __has_include("wifi_config_local.h")
#include "wifi_config_local.h"
#endif

#ifndef PAPILLON_WIFI_ENABLE_TIME_SYNC
#define PAPILLON_WIFI_ENABLE_TIME_SYNC 1
#endif

#ifndef PAPILLON_WIFI_SSID
#define PAPILLON_WIFI_SSID ""
#endif

#ifndef PAPILLON_WIFI_PASSWORD
#define PAPILLON_WIFI_PASSWORD ""
#endif

#ifndef PAPILLON_WIFI_MAX_RETRY
#define PAPILLON_WIFI_MAX_RETRY 5
#endif

#ifndef PAPILLON_WIFI_NTP_SERVER
#define PAPILLON_WIFI_NTP_SERVER "pool.ntp.org"
#endif

#ifndef PAPILLON_WIFI_TIMEZONE
#define PAPILLON_WIFI_TIMEZONE "CST-8"
#endif
