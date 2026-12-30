// GPU F port, 2026-12-30. Shared by the device probe and each computational
// path. build.py reads this list when generating the CUDA compilation flags.
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
namespace ppm_v100 {
inline constexpr int targets[] = {70, 75, 80, 86, 89, 90, 100, 101, 103, 120, 121};
inline bool supported(const char* name, int major, int minor) {
    if (!name || !*name || major < 7 || major > 12 || minor < 0 || minor > 9) return false;
    for (int target : targets) if (10 * major + minor == target) return true;
    return false;
}
}
