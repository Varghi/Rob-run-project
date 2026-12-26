#pragma once

#include <cstdint>
#include <cstddef>

namespace rb {

inline constexpr uint32_t kIpcVersion = 1;
inline constexpr uint32_t kIpcMagic = 0x5242534Eu; // "RBSN"
inline constexpr uint32_t kMaxEntities = 128;
inline constexpr uint32_t kEntityNameCap = 64;
inline constexpr wchar_t kIpcNamePrefix[] = L"Local\\RbkSnap_";
inline constexpr size_t kIpcNameCap = 64;

enum EntityFlags : uint32_t {
    kEntityValid   = 1u << 0,
    kEntityLocal   = 1u << 1,
    kEntityVisible = 1u << 2,
};

struct IpcVec3 {
    float x;
    float y;
    float z;
};

struct IpcEntity {
    uint64_t instance;
    IpcVec3 root;
    IpcVec3 head;
    IpcVec3 screen_head;
    IpcVec3 screen_feet;
    float distance;
    uint32_t flags;
    char name[kEntityNameCap];
};

struct IpcSnapshot {
    uint32_t magic;
    uint32_t version;
    volatile uint32_t seq;
    uint32_t pid;
    uint32_t build_id;
    uint32_t count;
    uint32_t tick_ms;
    uint32_t reserved;
    IpcEntity entities[kMaxEntities];
};

struct IpcConfig {
    uint32_t features;
    uint32_t reserved0;
    float max_distance;
    float fov_radius;
    float aim_smooth;
    uint32_t aim_button;
    float aim_height;
    uint32_t reserved1;
};

struct PayloadParams {
    uint32_t pid;
    uint32_t build_id;
    volatile uint32_t status; // 0 = pending, 1 = ready, other = failure
    uint32_t reserved;
};

static_assert(sizeof(IpcVec3) == 12, "IpcVec3 ABI mismatch");
static_assert(sizeof(IpcEntity) == 128, "IpcEntity ABI mismatch");
static_assert(sizeof(IpcSnapshot) == 16416, "IpcSnapshot ABI mismatch");
static_assert(sizeof(IpcConfig) == 32, "IpcConfig ABI mismatch");
static_assert(sizeof(PayloadParams) == 16, "PayloadParams ABI mismatch");

} // namespace rb
