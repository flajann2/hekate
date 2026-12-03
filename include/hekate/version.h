#pragma once

// Macros are not namespaced; the constexpr values below are.
#define HEKATE_VERSION_MAJOR 0
#define HEKATE_VERSION_MINOR 3
#define HEKATE_VERSION_PATCH 0
#define HEKATE_VERSION "0.3.0"

namespace hekate {
  inline constexpr int version_major = HEKATE_VERSION_MAJOR;
  inline constexpr int version_minor = HEKATE_VERSION_MINOR;
  inline constexpr int version_patch = HEKATE_VERSION_PATCH;
  inline constexpr const char *version = HEKATE_VERSION;
} // namespace hekate
