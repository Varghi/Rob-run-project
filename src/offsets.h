#pragma once
#include <cstddef>
#include <cstdint>

namespace offsets {
    inline constexpr const char* kBuildId = "27650318";
    inline constexpr uintptr_t kWyfUpdateRva = 0xA5D3F0;
    inline constexpr uint64_t kStaleMs = 2000;
    inline constexpr uint64_t kHeadResolveMs = 5000;
    inline constexpr float kDefaultHeight = 1.75f;
    inline constexpr size_t kBoneOffsets[] = {
        0x48, 0x50, 0x58, 0x60, 0x68, 0x70, 0x78, 0x80, 0x88, 0x90,
        0x98, 0xA8, 0xE8, 0x118, 0x120,
    };
}
