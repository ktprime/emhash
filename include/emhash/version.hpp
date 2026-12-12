#pragma once

// emhash version macros
// Keep these in sync with the root VERSION file; scripts/check_version.py verifies them.
// SPDX-License-Identifier: MIT
// Copyright (c) 2019-2026 Huang Yuanbing bailuzhou@163.com

#define EMHASH_VERSION_MAJOR 1
#define EMHASH_VERSION_MINOR 4
#define EMHASH_VERSION_PATCH 0
#define EMHASH_VERSION_STRING "1.4.0"

#define EMHASH_VERSION_CODE ((EMHASH_VERSION_MAJOR << 16) | (EMHASH_VERSION_MINOR << 8) | EMHASH_VERSION_PATCH)

#define EMHASH_VERSION_AT_LEAST(major, minor, patch)                                                                   \
    ((EMHASH_VERSION_MAJOR > (major)) || (EMHASH_VERSION_MAJOR == (major) && EMHASH_VERSION_MINOR > (minor)) ||        \
     (EMHASH_VERSION_MAJOR == (major) && EMHASH_VERSION_MINOR == (minor) && EMHASH_VERSION_PATCH >= (patch)))

#define EMHASH_VERSION_BEFORE(major, minor, patch) (!EMHASH_VERSION_AT_LEAST(major, minor, patch))

#if defined(__cplusplus) && (__cplusplus >= 201703L || (defined(_MSVC_LANG) && _MSVC_LANG >= 201703L))
namespace emhash {

inline constexpr int version_major = EMHASH_VERSION_MAJOR;
inline constexpr int version_minor = EMHASH_VERSION_MINOR;
inline constexpr int version_patch = EMHASH_VERSION_PATCH;
inline constexpr int version_code = EMHASH_VERSION_CODE;
inline constexpr const char* version_string = EMHASH_VERSION_STRING;

} // namespace emhash
#endif
