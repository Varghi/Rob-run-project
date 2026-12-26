#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <cstdint>
#include <vector>

#include "../common/rb_ipc.h"
#include "game.h"

namespace rb {

class SnapshotClient {
public:
    SnapshotClient() = default;
    ~SnapshotClient();

    SnapshotClient(const SnapshotClient&) = delete;
    SnapshotClient& operator=(const SnapshotClient&) = delete;

    bool Open(uint32_t pid);
    void Close();
    bool IsOpen() const { return view_ != nullptr; }
    uint32_t Pid() const { return pid_; }
    bool Read(std::vector<EntityInfo>& out);

private:
    HANDLE mapping_ = nullptr;
    const IpcSnapshot* view_ = nullptr;
    uint32_t pid_ = 0;
};

} /* namespace rb */
