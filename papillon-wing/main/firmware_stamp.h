#pragma once
/* Shared view of the build stamp produced by scripts/build_v6_0_2.sh.
 *
 * firmware_version.h is auto-generated and does not exist at all when someone
 * builds with a bare `idf.py build`, so every consumer needs the same set of
 * fallbacks. They live here rather than being repeated per translation unit.
 *
 * The #ifndef guards are load-bearing: an undefined macro inside `#if
 * !CONFIG_X` evaluates to 0 and `!0` is true, so a missing macro silently
 * takes the wrong branch instead of failing the build.
 *
 * Three distinct numbers, easy to confuse:
 *   PAPILLON_FW_VERSION_NAME  semantic version, for humans ("1.4.0")
 *   PAPILLON_FW_VERSION_CODE  release ordinal — OTA compares this, and it
 *                             advances only on `build_v6_0_2.sh --release`
 *   PAPILLON_FW_BUILD         build ordinal — advances on every build, purely
 *                             diagnostic, never compared
 */

#if __has_include("firmware_version.h")
#include "firmware_version.h"
#endif

#ifndef PAPILLON_FW_VERSION_NAME
#define PAPILLON_FW_VERSION_NAME "0.0.0"
#endif
#ifndef PAPILLON_FW_VERSION_CODE
#define PAPILLON_FW_VERSION_CODE 0
#endif
#ifndef PAPILLON_FW_BUILD
#define PAPILLON_FW_BUILD 0
#endif
#ifndef PAPILLON_FW_BUILD_STR
#define PAPILLON_FW_BUILD_STR "0"
#endif
#ifndef PAPILLON_FW_GIT_SHA
#define PAPILLON_FW_GIT_SHA "unknown"
#endif
#ifndef PAPILLON_FW_BUILD_DATE
#define PAPILLON_FW_BUILD_DATE "unknown"
#endif
/* 1 when this image came out of `--release`, 0 for a verification build. A
 * verification build deliberately reports the *previous* release's
 * version_code, so the two cannot be told apart by version_code alone — and
 * "am I looking at the image we actually published?" is the first question
 * during release verification. */
#ifndef PAPILLON_FW_IS_RELEASE
#define PAPILLON_FW_IS_RELEASE 0
#endif
