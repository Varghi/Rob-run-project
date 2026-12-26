#include "snapshot.h"

#include <cstring>
#include <string>

namespace rb {
namespace {

std::wstring snapshot_name(uint32_t pid)
{
    std::wstring name(kIpcNamePrefix);
    name += std::to_wstring(pid);
    return name;
}

} /* namespace */

SnapshotClient::~SnapshotClient()
{
    Close();
}

bool SnapshotClient::Open(uint32_t pid)
{
    Close();
    if (pid == 0) return false;

    const std::wstring name = snapshot_name(pid);
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name.c_str());
    if (!mapping) return false;

    void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(IpcSnapshot));
    if (!view) {
        CloseHandle(mapping);
        return false;
    }

    mapping_ = mapping;
    view_ = static_cast<const IpcSnapshot*>(view);
    pid_ = pid;
    return true;
}

void SnapshotClient::Close()
{
    if (view_) {
        UnmapViewOfFile(view_);
        view_ = nullptr;
    }
    if (mapping_) {
        CloseHandle(mapping_);
        mapping_ = nullptr;
    }
    pid_ = 0;
}

bool SnapshotClient::Read(std::vector<EntityInfo>& out)
{
    out.clear();
    if (!view_ || pid_ == 0) return false;

    IpcSnapshot local{};
    bool stable = false;

    for (int attempt = 0; attempt < 16; ++attempt) {
        const uint32_t before = view_->seq;
        if (before & 1u) {
            SwitchToThread();
            continue;
        }

        MemoryBarrier();
        std::memcpy(&local, view_, sizeof(local));
        MemoryBarrier();

        const uint32_t after = view_->seq;
        if (before == after && (after & 1u) == 0) {
            stable = true;
            break;
        }
        SwitchToThread();
    }

    if (!stable) return false;
    if (local.magic != kIpcMagic || local.version != kIpcVersion) return false;
    if (local.pid != pid_) return false;
    if (local.tick_ms == 0) return false;
    if (static_cast<uint32_t>(GetTickCount() - local.tick_ms) > 1500u) return false;
    if (local.count > kMaxEntities) return false;

    out.reserve(local.count);
    for (uint32_t i = 0; i < local.count; ++i) {
        const IpcEntity& source = local.entities[i];
        if ((source.flags & kEntityValid) == 0) continue;

        EntityInfo entity{};
        entity.instance = source.instance;
        entity.root = { source.root.x, source.root.y, source.root.z };
        entity.head = { source.head.x, source.head.y, source.head.z };
        entity.screen_head = { source.screen_head.x, source.screen_head.y,
                               source.screen_head.z };
        entity.screen_feet = { source.screen_feet.x, source.screen_feet.y,
                               source.screen_feet.z };
        entity.distance = source.distance;
        entity.valid = true;
        entity.is_local = (source.flags & kEntityLocal) != 0;

        const void* terminator = std::memchr(source.name, '\0', kEntityNameCap);
        const size_t length = terminator
            ? static_cast<const char*>(terminator) - source.name
            : static_cast<size_t>(kEntityNameCap);
        entity.name.assign(source.name, length);
        out.push_back(std::move(entity));
    }

    return true;
}

} /* namespace rb */
