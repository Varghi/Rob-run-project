#include "game.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include "pe.h"

namespace rb {
namespace {

/* Build 27650318 layout values. */
constexpr ULONGLONG kHeadResolveMs = 5000;
constexpr ULONGLONG kStaleMs = 2000;
constexpr float kDefaultHeight = 1.75f;
constexpr uint64_t kBoneOffsets[] = {
    0x48, 0x50, 0x58, 0x60, 0x68, 0x70, 0x78, 0x80, 0x88, 0x90,
    0x98, 0xA8, 0xE8, 0x118, 0x120
};

bool contains_head(const std::wstring& value)
{
    if (value.size() < 4) return false;

    for (size_t i = 0; i + 4 <= value.size(); ++i) {
        wchar_t c0 = value[i];
        wchar_t c1 = value[i + 1];
        wchar_t c2 = value[i + 2];
        wchar_t c3 = value[i + 3];

        if (c0 >= L'A' && c0 <= L'Z') c0 = static_cast<wchar_t>(c0 + 32);
        if (c1 >= L'A' && c1 <= L'Z') c1 = static_cast<wchar_t>(c1 + 32);
        if (c2 >= L'A' && c2 <= L'Z') c2 = static_cast<wchar_t>(c2 + 32);
        if (c3 >= L'A' && c3 <= L'Z') c3 = static_cast<wchar_t>(c3 + 32);

        if (c0 == L'h' && c1 == L'e' && c2 == L'a' && c3 == L'd') return true;
    }
    return false;
}

} /* namespace */

void Game::Shutdown()
{
    kvc_ = nullptr;
    rc_ = nullptr;
    il2cpp_ = nullptr;
    pid_ = 0;
    ready_ = false;

    class_get_type_ = 0;
    type_get_object_ = 0;
    array_length_ = 0;

    wyf_class_ = 0;
    component_class_ = 0;
    transform_class_ = 0;
    camera_class_ = 0;
    object_class_ = 0;
    resources_class_ = 0;

    get_transform_ = 0;
    get_position_ = 0;
    get_child_ = 0;
    get_child_count_ = 0;
    get_name_ = 0;
    camera_get_main_ = 0;
    world_to_screen_ = 0;
    find_objects_of_type_ = 0;
    find_objects_by_type_ = 0;
    resources_find_all_ = 0;
    find_mode_ = -1;
    type_obj_ = 0;

    camera_ = 0;
    camera_transform_ = 0;
    camera_pos_ = {};
    caches_.clear();
    entities_.clear();
}

bool Game::ResolveExtraExports(uint64_t game_assembly_base)
{
    if (!FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_class_get_type", class_get_type_)) {
        return false;
    }
    if (!FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_type_get_object", type_get_object_)) {
        return false;
    }

    if (!FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_array_length", array_length_)) {
        array_length_ = 0;
    }
    return true;
}

bool Game::ResolveApi()
{
    if (!il2cpp_->FindClass("", "wyf", wyf_class_)) return false;
    if (!il2cpp_->FindClass("UnityEngine", "Component", component_class_)) return false;
    if (!il2cpp_->FindClass("UnityEngine", "Transform", transform_class_)) return false;
    if (!il2cpp_->FindClass("UnityEngine", "Camera", camera_class_)) return false;
    if (!il2cpp_->FindClass("UnityEngine", "Object", object_class_)) return false;

    if (!il2cpp_->ClassGetMethodFromName(component_class_, "get_transform", 0, get_transform_)) return false;
    if (!il2cpp_->ClassGetMethodFromName(transform_class_, "get_position", 0, get_position_)) return false;
    if (!il2cpp_->ClassGetMethodFromName(transform_class_, "GetChild", 1, get_child_)) return false;
    if (!il2cpp_->ClassGetMethodFromName(transform_class_, "get_childCount", 0, get_child_count_)) return false;
    if (!il2cpp_->ClassGetMethodFromName(object_class_, "get_name", 0, get_name_)) return false;
    if (!il2cpp_->ClassGetMethodFromName(camera_class_, "get_main", 0, camera_get_main_)) return false;
    if (!il2cpp_->ClassGetMethodFromName(camera_class_, "WorldToScreenPoint", 1, world_to_screen_)) return false;

    if (il2cpp_->ClassGetMethodFromName(object_class_, "FindObjectsOfType", 1, find_objects_of_type_)) {
        find_mode_ = 0;
    } else if (il2cpp_->ClassGetMethodFromName(object_class_, "FindObjectsByType", 2, find_objects_by_type_)) {
        find_mode_ = 1;
    } else {
        find_objects_of_type_ = 0;
        find_objects_by_type_ = 0;
        find_mode_ = -1;
    }

    if (find_mode_ < 0) {
        if (il2cpp_->FindClass("UnityEngine", "Resources", resources_class_) &&
            il2cpp_->ClassGetMethodFromName(resources_class_, "FindObjectsOfTypeAll", 1, resources_find_all_)) {
            find_mode_ = 2;
        }
    }

    if (find_mode_ < 0) return false;
    return true;
}

bool Game::Init(Kvc& kvc, RemoteCall& rc, Il2CppRemote& il2cpp, uint32_t pid)
{
    if (ready_) return true;
    if (pid == 0 || !rc.IsReady() || !il2cpp.Ready()) return false;

    kvc_ = &kvc;
    rc_ = &rc;
    il2cpp_ = &il2cpp;
    pid_ = pid;

    ModuleInfo ga{};
    if (!FindModule(kvc, pid, L"GameAssembly.dll", ga)) {
        Shutdown();
        return false;
    }

    if (!ResolveExtraExports(ga.base)) {
        Shutdown();
        return false;
    }

    if (!ResolveApi()) {
        Shutdown();
        return false;
    }

    uint64_t type = 0;
    if (!rc_->Call(class_get_type_, wyf_class_, 0, 0, 0, &type) || type == 0) {
        Shutdown();
        return false;
    }

    if (!rc_->Call(type_get_object_, type, 0, 0, 0, &type_obj_) || type_obj_ == 0) {
        Shutdown();
        return false;
    }

    ready_ = true;
    return true;
}

bool Game::Invoke(uint64_t method, uint64_t obj,
                  const void* const* args, const size_t* sizes,
                  size_t count, uint64_t& ret)
{
    if (!il2cpp_ || !il2cpp_->Ready() || method == 0) return false;
    return il2cpp_->RuntimeInvoke(method, obj, args, sizes, count, ret);
}

bool Game::GetPosition(uint64_t transform, Vec3& out)
{
    if (transform == 0 || get_position_ == 0) return false;

    uint64_t boxed = 0;
    if (!Invoke(get_position_, transform, nullptr, nullptr, 0, boxed) || boxed == 0) {
        return false;
    }

    uint64_t value_ptr = 0;
    if (!il2cpp_->ObjectUnbox(boxed, value_ptr)) return false;
    return il2cpp_->ReadBytes(value_ptr, &out, sizeof(out));
}

uint64_t Game::GetTransform(uint64_t component)
{
    if (component == 0 || get_transform_ == 0) return 0;

    uint64_t transform = 0;
    if (!Invoke(get_transform_, component, nullptr, nullptr, 0, transform)) return 0;
    return transform;
}

int32_t Game::GetChildCount(uint64_t transform)
{
    if (transform == 0 || get_child_count_ == 0) return 0;

    uint64_t boxed = 0;
    if (!Invoke(get_child_count_, transform, nullptr, nullptr, 0, boxed) || boxed == 0) {
        return 0;
    }

    uint64_t value_ptr = 0;
    if (!il2cpp_->ObjectUnbox(boxed, value_ptr)) return 0;

    int32_t count = 0;
    if (!il2cpp_->ReadBytes(value_ptr, &count, sizeof(count))) return 0;
    return count;
}

uint64_t Game::GetChild(uint64_t transform, int index)
{
    if (transform == 0 || get_child_ == 0) return 0;

    int32_t idx = index;
    const void* args[1] = { &idx };
    size_t sizes[1] = { sizeof(idx) };

    uint64_t child = 0;
    if (!Invoke(get_child_, transform, args, sizes, 1, child)) return 0;
    return child;
}

bool Game::GetNameWide(uint64_t obj, std::wstring& out)
{
    out.clear();
    if (obj == 0 || get_name_ == 0) return false;

    uint64_t str = 0;
    if (!Invoke(get_name_, obj, nullptr, nullptr, 0, str) || str == 0) return false;

    uint32_t length = 0;
    if (!il2cpp_->ReadU32(str + 0x10, length)) return false;
    if (length == 0) return true;
    if (length > 256) return false;

    std::vector<wchar_t> buf(length);
    if (!il2cpp_->ReadBytes(str + 0x14, buf.data(),
                            static_cast<size_t>(length) * sizeof(wchar_t))) {
        return false;
    }

    out.assign(buf.data(), buf.size());
    return true;
}

bool Game::GetNameUtf8(uint64_t obj, std::string& out)
{
    out.clear();

    std::wstring wide;
    if (!GetNameWide(obj, wide)) return false;
    if (wide.empty()) return true;

    int need = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                                   static_cast<int>(wide.size()),
                                   nullptr, 0, nullptr, nullptr);
    if (need <= 0) return false;

    out.resize(static_cast<size_t>(need));
    int got = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                                  static_cast<int>(wide.size()),
                                  out.data(), need, nullptr, nullptr);
    if (got <= 0) {
        out.clear();
        return false;
    }
    return true;
}

bool Game::WorldToScreenCamera(uint64_t camera, const Vec3& world, Vec3& screen)
{
    if (camera == 0 || world_to_screen_ == 0) return false;

    Vec3 copy = world;
    const void* args[1] = { &copy };
    size_t sizes[1] = { sizeof(copy) };

    uint64_t boxed = 0;
    if (!Invoke(world_to_screen_, camera, args, sizes, 1, boxed) || boxed == 0) {
        return false;
    }

    uint64_t value_ptr = 0;
    if (!il2cpp_->ObjectUnbox(boxed, value_ptr)) return false;
    return il2cpp_->ReadBytes(value_ptr, &screen, sizeof(screen));
}

bool Game::WorldToScreen(const Vec3& world, Vec3& screen)
{
    if (camera_ == 0) return false;
    return WorldToScreenCamera(camera_, world, screen);
}

uint64_t Game::FindHeadByBones(uint64_t instance)
{
    uint64_t best_transform = 0;
    float best_y = -FLT_MAX;

    for (uint64_t offset : kBoneOffsets) {
        uint64_t transform = 0;
        if (!il2cpp_->ReadU64(instance + offset, transform) || transform == 0) {
            continue;
        }

        Vec3 pos{};
        if (!GetPosition(transform, pos)) continue;

        if (pos.y > best_y) {
            best_y = pos.y;
            best_transform = transform;
        }
    }

    return best_transform;
}

uint64_t Game::FindHeadByName(uint64_t root_transform)
{
    if (root_transform == 0) return 0;

    struct Node {
        uint64_t transform;
        int depth;
    };

    std::vector<Node> stack;
    stack.push_back({ root_transform, 0 });
    int visited = 0;

    while (!stack.empty() && visited < 512) {
        Node node = stack.back();
        stack.pop_back();
        ++visited;

        if (node.transform != root_transform) {
            std::wstring name;
            if (GetNameWide(node.transform, name) && contains_head(name)) {
                return node.transform;
            }
        }

        if (node.depth >= 12) continue;

        int count = GetChildCount(node.transform);
        if (count < 0) count = 0;
        if (count > 64) count = 64;

        for (int i = 0; i < count; ++i) {
            uint64_t child = GetChild(node.transform, i);
            if (child != 0) stack.push_back({ child, node.depth + 1 });
        }
    }

    return 0;
}

bool Game::GetArrayLength(uint64_t array, uint64_t& length)
{
    if (array == 0) return false;

    if (array_length_ != 0) {
        uint64_t r = 0;
        if (!rc_->Call(array_length_, array, 0, 0, 0, &r)) return false;
        length = r & 0xFFFFFFFFull;
        return true;
    }

    uint32_t n = 0;
    if (!il2cpp_->ReadU32(array + 0x18, n)) return false;
    length = n;
    return true;
}

bool Game::GetEntitiesArray(uint64_t& array)
{
    array = 0;
    if (find_mode_ < 0 || type_obj_ == 0) return false;

    uint64_t ret = 0;

    if (find_mode_ == 0) {
        const void* args[1] = { &type_obj_ };
        size_t sizes[1] = { sizeof(type_obj_) };
        if (!Invoke(find_objects_of_type_, 0, args, sizes, 1, ret)) return false;
    } else if (find_mode_ == 1) {
        int32_t sort = 0;
        const void* args[2] = { &type_obj_, &sort };
        size_t sizes[2] = { sizeof(type_obj_), sizeof(sort) };
        if (!Invoke(find_objects_by_type_, 0, args, sizes, 2, ret)) return false;
    } else {
        const void* args[1] = { &type_obj_ };
        size_t sizes[1] = { sizeof(type_obj_) };
        if (!Invoke(resources_find_all_, 0, args, sizes, 1, ret)) return false;
    }

    if (ret == 0) return false;
    array = ret;
    return true;
}

bool Game::UpdateCamera()
{
    if (camera_get_main_ == 0) return false;

    uint64_t cam = 0;
    if (!Invoke(camera_get_main_, 0, nullptr, nullptr, 0, cam) || cam == 0) {
        return false;
    }

    if (cam != camera_ || camera_transform_ == 0) {
        uint64_t transform = GetTransform(cam);
        if (transform == 0) return false;
        camera_ = cam;
        camera_transform_ = transform;
    }

    Vec3 pos{};
    if (!GetPosition(camera_transform_, pos)) {
        camera_transform_ = 0;
        return false;
    }

    camera_pos_ = pos;
    return true;
}

bool Game::Refresh(float max_distance, size_t max_entities)
{
    if (!ready_) return false;

    entities_.clear();
    if (max_entities == 0) return false;

    if (!UpdateCamera()) return false;

    uint64_t array = 0;
    if (!GetEntitiesArray(array)) return false;

    uint64_t count = 0;
    if (!GetArrayLength(array, count)) return false;
    if (count == 0) {
        caches_.clear();
        return false;
    }
    if (count > 4096) count = 4096;

    ULONGLONG now = GetTickCount64();
    std::vector<EntityInfo> out;
    out.reserve(std::min<size_t>(static_cast<size_t>(count), max_entities));

    for (uint64_t i = 0; i < count && out.size() < max_entities; ++i) {
        uint64_t instance = 0;
        if (!il2cpp_->ReadU64(array + 0x20 + i * 8, instance) || instance == 0) {
            continue;
        }

        size_t ci = caches_.size();
        for (size_t j = 0; j < caches_.size(); ++j) {
            if (caches_[j].instance == instance) {
                ci = j;
                break;
            }
        }

        if (ci == caches_.size()) {
            Cache c{};
            c.instance = instance;
            caches_.push_back(c);
        }

        Cache& c = caches_[ci];
        c.last_seen = now;

        if (c.root_transform == 0) {
            uint64_t transform = GetTransform(instance);
            if (transform == 0) continue;
            c.root_transform = transform;
        }

        Vec3 root{};
        if (!GetPosition(c.root_transform, root)) {
            c.root_transform = 0;
            continue;
        }

        if (c.name.empty()) {
            std::string name;
            if (GetNameUtf8(instance, name)) c.name = name;
        }

        if (c.head_transform == 0 || now - c.head_resolved > kHeadResolveMs) {
            uint64_t head_transform = FindHeadByBones(instance);
            if (head_transform == 0) head_transform = FindHeadByName(c.root_transform);
            c.head_transform = head_transform;
            c.head_resolved = now;
        }

        Vec3 head = root;
        if (c.head_transform != 0) {
            Vec3 head_pos{};
            if (GetPosition(c.head_transform, head_pos)) {
                head = head_pos;
            } else {
                c.head_transform = 0;
                head.y += kDefaultHeight;
            }
        } else {
            head.y += kDefaultHeight;
        }

        Vec3 feet = root;
        if (head.y - root.y < 0.5f) feet.y = head.y - kDefaultHeight;

        Vec3 screen_head{};
        Vec3 screen_feet{};
        bool ok_head = WorldToScreenCamera(camera_, head, screen_head);
        bool ok_feet = WorldToScreenCamera(camera_, feet, screen_feet);

        float dx = camera_pos_.x - head.x;
        float dy = camera_pos_.y - head.y;
        float dz = camera_pos_.z - head.z;
        float distance = std::sqrt(dx * dx + dy * dy + dz * dz);

        if (max_distance > 0.0f && distance > max_distance) continue;

        EntityInfo info{};
        info.instance = instance;
        info.root = root;
        info.head = head;
        info.screen_head = screen_head;
        info.screen_feet = screen_feet;
        info.distance = distance;
        info.valid = ok_head && ok_feet &&
                     screen_head.z > 0.0f && screen_feet.z > 0.0f &&
                     std::isfinite(screen_head.x) && std::isfinite(screen_head.y) &&
                     std::isfinite(screen_feet.x) && std::isfinite(screen_feet.y);
        info.is_local = local_exclude_ > 0.0f && distance < local_exclude_;
        info.name = c.name;

        out.push_back(std::move(info));
    }

    caches_.erase(std::remove_if(caches_.begin(), caches_.end(),
        [now](const Cache& c) { return now - c.last_seen > kStaleMs; }),
        caches_.end());

    entities_.swap(out);
    return !entities_.empty();
}

} /* namespace rb */
