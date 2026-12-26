#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

#include <windows.h>

#include "il2cpp_remote.h"

namespace rb {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct EntityInfo {
    uint64_t instance = 0;
    Vec3 root{};
    Vec3 head{};
    Vec3 screen_head{};
    Vec3 screen_feet{};
    float distance = 0.0f;
    bool valid = false;
    bool is_local = false;
    std::string name;
};

class Game {
public:
    Game() = default;

    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;

    bool Init(Kvc& kvc, RemoteCall& rc, Il2CppRemote& il2cpp, uint32_t pid);
    void Shutdown();
    bool Ready() const { return ready_; }

    bool Refresh(float max_distance = 0.0f, size_t max_entities = 64);
    bool UpdateCamera();
    bool WorldToScreen(const Vec3& world, Vec3& screen);
    bool WorldToScreenCamera(uint64_t camera, const Vec3& world, Vec3& screen);

    const std::vector<EntityInfo>& Entities() const { return entities_; }
    uint64_t Camera() const { return camera_; }
    uint64_t WyfClass() const { return wyf_class_; }
    void SetLocalDistance(float distance) { local_exclude_ = distance; }

private:
    struct Cache {
        uint64_t instance = 0;
        uint64_t root_transform = 0;
        uint64_t head_transform = 0;
        ULONGLONG head_resolved = 0;
        ULONGLONG last_seen = 0;
        std::string name;
    };

    bool ResolveApi();
    bool ResolveExtraExports(uint64_t game_assembly_base);

    bool Invoke(uint64_t method, uint64_t obj,
                const void* const* args, const size_t* sizes,
                size_t count, uint64_t& ret);

    bool GetPosition(uint64_t transform, Vec3& out);
    uint64_t GetTransform(uint64_t component);
    int32_t GetChildCount(uint64_t transform);
    uint64_t GetChild(uint64_t transform, int index);
    bool GetNameWide(uint64_t obj, std::wstring& out);
    bool GetNameUtf8(uint64_t obj, std::string& out);

    uint64_t FindHeadByBones(uint64_t instance);
    uint64_t FindHeadByName(uint64_t root_transform);

    bool GetEntitiesArray(uint64_t& array);
    bool GetArrayLength(uint64_t array, uint64_t& length);

    Kvc* kvc_ = nullptr;
    RemoteCall* rc_ = nullptr;
    Il2CppRemote* il2cpp_ = nullptr;
    uint32_t pid_ = 0;
    bool ready_ = false;

    uint64_t class_get_type_ = 0;
    uint64_t type_get_object_ = 0;
    uint64_t array_length_ = 0;

    uint64_t wyf_class_ = 0;
    uint64_t component_class_ = 0;
    uint64_t transform_class_ = 0;
    uint64_t camera_class_ = 0;
    uint64_t object_class_ = 0;
    uint64_t resources_class_ = 0;

    uint64_t get_transform_ = 0;
    uint64_t get_position_ = 0;
    uint64_t get_child_ = 0;
    uint64_t get_child_count_ = 0;
    uint64_t get_name_ = 0;
    uint64_t camera_get_main_ = 0;
    uint64_t world_to_screen_ = 0;
    uint64_t find_objects_of_type_ = 0;
    uint64_t find_objects_by_type_ = 0;
    uint64_t resources_find_all_ = 0;
    int find_mode_ = -1;
    uint64_t type_obj_ = 0;

    uint64_t camera_ = 0;
    uint64_t camera_transform_ = 0;
    Vec3 camera_pos_{};
    float local_exclude_ = 0.0f;

    std::vector<Cache> caches_;
    std::vector<EntityInfo> entities_;
};

} /* namespace rb */
