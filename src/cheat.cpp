#include "cheat.h"
#include "il2cpp.h"
#include "obf.h"
#include "offsets.h"
#include "log.h"
#include <MinHook.h>
#include <imgui.h>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <string>
#include <cmath>
#include <cfloat>
#include <cstdio>
#include <cstring>
#include <algorithm>

Config g_config;
bool g_menu_open = false;

struct GameApi {
    bool ready = false;
    Il2CppClass* wyf_class = nullptr;
    Il2CppClass* component_class = nullptr;
    Il2CppClass* transform_class = nullptr;
    Il2CppClass* camera_class = nullptr;
    Il2CppClass* object_class = nullptr;
    const MethodInfo* get_transform = nullptr;
    const MethodInfo* get_position = nullptr;
    const MethodInfo* get_child = nullptr;
    const MethodInfo* get_child_count = nullptr;
    const MethodInfo* get_name = nullptr;
    const MethodInfo* camera_get_main = nullptr;
    const MethodInfo* world_to_screen = nullptr;
};

static GameApi g_api;

struct CachedEntity {
    EntityInfo info{};
    void* head_transform = nullptr;
    ULONGLONG last_seen = 0;
    ULONGLONG head_resolved = 0;
};

static std::mutex g_mutex;
static std::unordered_map<uintptr_t, CachedEntity> g_entities;

using UpdateFn = void(__fastcall*)(void*);
static UpdateFn g_orig_update = nullptr;
static uintptr_t g_game_assembly_base = 0;
static void* g_game_hook_target = nullptr;
static bool g_game_hook_installed = false;
static bool g_game_hook_enabled = false;
static bool g_game_hook_failed = false;
static int* g_capturing = nullptr;

static float Dist(const Vec3& a, const Vec3& b) {
    float dx = a.x - b.x;
    float dy = a.y - b.y;
    float dz = a.z - b.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

static Il2CppObject* Invoke(const MethodInfo* method, void* obj, void** params = nullptr) {
    if (!method || !g_il2cpp.runtime_invoke) return nullptr;
    Il2CppException* exc = nullptr;
    return g_il2cpp.runtime_invoke(method, obj, params, &exc);
}

static bool GetPosition(void* transform, Vec3& out) {
    if (!transform || !g_api.get_position || !g_il2cpp.object_unbox) return false;
    Il2CppObject* ret = Invoke(g_api.get_position, transform);
    if (!ret) return false;
    auto* value = reinterpret_cast<Vec3*>(g_il2cpp.object_unbox(ret));
    if (!value) return false;
    out = *value;
    return true;
}

static void* GetTransform(void* component) {
    if (!component || !g_api.get_transform) return nullptr;
    return Invoke(g_api.get_transform, component);
}

static bool WorldToScreen(void* camera, const Vec3& world, Vec3& screen) {
    if (!camera || !g_api.world_to_screen || !g_il2cpp.object_unbox) return false;
    Vec3 copy = world;
    void* args[1] = { &copy };
    Il2CppObject* ret = Invoke(g_api.world_to_screen, camera, args);
    if (!ret) return false;
    auto* value = reinterpret_cast<Vec3*>(g_il2cpp.object_unbox(ret));
    if (!value) return false;
    screen = *value;
    return true;
}

static int GetChildCount(void* transform) {
    if (!transform || !g_api.get_child_count || !g_il2cpp.object_unbox) return 0;
    Il2CppObject* ret = Invoke(g_api.get_child_count, transform);
    if (!ret) return 0;
    auto* value = reinterpret_cast<int32_t*>(g_il2cpp.object_unbox(ret));
    return value ? *value : 0;
}

static void* GetChild(void* transform, int index) {
    if (!transform || !g_api.get_child) return nullptr;
    int32_t idx = index;
    void* args[1] = { &idx };
    return Invoke(g_api.get_child, transform, args);
}

static std::wstring GetNameStr(void* obj) {
    if (!obj || !g_api.get_name) return L"";
    Il2CppObject* ret = Invoke(g_api.get_name, obj);
    if (!ret) return L"";
    auto* str = reinterpret_cast<Il2CppString*>(ret);
    if (str->length <= 0 || str->length > 256) return L"";
    return std::wstring(str->chars, str->length);
}

static bool ContainsHead(const std::wstring& value) {
    wchar_t buf[4] = { L'h', L'e', L'a', L'd' };
    for (size_t i = 0; i + 4 <= value.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < 4; ++j) {
            wchar_t c = value[i + j];
            if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c + 32);
            if (c != buf[j]) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

static void* FindHeadByName(void* root) {
    if (!root) return nullptr;

    struct Node {
        void* transform;
        int depth;
    };

    std::vector<Node> stack;
    stack.push_back({ root, 0 });
    int visited = 0;

    while (!stack.empty() && visited < 512) {
        Node node = stack.back();
        stack.pop_back();
        ++visited;

        if (node.transform != root) {
            if (ContainsHead(GetNameStr(node.transform))) return node.transform;
        }

        if (node.depth >= 12) continue;

        int count = GetChildCount(node.transform);
        if (count < 0) count = 0;
        if (count > 64) count = 64;
        for (int i = 0; i < count; ++i) {
            void* child = GetChild(node.transform, i);
            if (child) stack.push_back({ child, node.depth + 1 });
        }
    }
    return nullptr;
}

static void* FindHeadByBones(void* self) {
    void* best_transform = nullptr;
    float best_y = -FLT_MAX;

    for (size_t offset : offsets::kBoneOffsets) {
        void* transform = *reinterpret_cast<void**>(reinterpret_cast<char*>(self) + offset);
        if (!transform) continue;
        Vec3 pos;
        if (!GetPosition(transform, pos)) continue;
        if (pos.y > best_y) {
            best_y = pos.y;
            best_transform = transform;
        }
    }
    return best_transform;
}

static bool ResolveApi() {
    if (g_api.ready) return true;
    if (!g_il2cpp.class_get_method_from_name || !g_il2cpp.runtime_invoke || !g_il2cpp.object_unbox) {
        return false;
    }

    g_api.wyf_class = FindClass(XS(""), XS("wyf"));
    g_api.component_class = FindClass(XS("UnityEngine"), XS("Component"));
    g_api.transform_class = FindClass(XS("UnityEngine"), XS("Transform"));
    g_api.camera_class = FindClass(XS("UnityEngine"), XS("Camera"));
    g_api.object_class = FindClass(XS("UnityEngine"), XS("Object"));

    if (!g_api.wyf_class || !g_api.component_class || !g_api.transform_class ||
        !g_api.camera_class || !g_api.object_class) {
        return false;
    }

    g_api.get_transform = g_il2cpp.class_get_method_from_name(g_api.component_class, XS("get_transform"), 0);
    g_api.get_position = g_il2cpp.class_get_method_from_name(g_api.transform_class, XS("get_position"), 0);
    g_api.get_child = g_il2cpp.class_get_method_from_name(g_api.transform_class, XS("GetChild"), 1);
    g_api.get_child_count = g_il2cpp.class_get_method_from_name(g_api.transform_class, XS("get_childCount"), 0);
    g_api.get_name = g_il2cpp.class_get_method_from_name(g_api.object_class, XS("get_name"), 0);
    g_api.camera_get_main = g_il2cpp.class_get_method_from_name(g_api.camera_class, XS("get_main"), 0);
    g_api.world_to_screen = g_il2cpp.class_get_method_from_name(g_api.camera_class, XS("WorldToScreenPoint"), 1);

    g_api.ready = g_api.get_transform && g_api.get_position && g_api.get_child &&
                  g_api.get_child_count && g_api.get_name && g_api.camera_get_main &&
                  g_api.world_to_screen;
    if (g_api.ready) {
        Log("il2cpp api ready");
    } else {
        static bool logged = false;
        if (!logged) {
            logged = true;
            Log("ResolveApi failed: wyf=%p component=%p transform=%p camera=%p object=%p",
                g_api.wyf_class, g_api.component_class, g_api.transform_class,
                g_api.camera_class, g_api.object_class);
        }
    }
    return g_api.ready;
}

static void ProcessEntity(void* self) {
    if (!self || !ResolveApi()) return;

    void* camera = Invoke(g_api.camera_get_main, nullptr);
    if (!camera) return;

    void* camera_transform = GetTransform(camera);
    Vec3 camera_pos;
    if (!GetPosition(camera_transform, camera_pos)) return;

    void* root_transform = GetTransform(self);
    Vec3 root;
    if (!GetPosition(root_transform, root)) return;

    ULONGLONG now = GetTickCount64();

    std::lock_guard<std::mutex> lock(g_mutex);
    auto& cached = g_entities[reinterpret_cast<uintptr_t>(self)];
    cached.last_seen = now;

    if (!cached.head_transform || now - cached.head_resolved > offsets::kHeadResolveMs) {
        void* head = FindHeadByName(root_transform);
        if (!head) head = FindHeadByBones(self);
        cached.head_transform = head;
        cached.head_resolved = now;
    }

    Vec3 head = root;
    if (cached.head_transform) {
        Vec3 bone_pos;
        if (GetPosition(cached.head_transform, bone_pos)) head = bone_pos;
        else head.y += offsets::kDefaultHeight;
    } else {
        head.y += offsets::kDefaultHeight;
    }

    Vec3 feet_world = root;
    if (head.y - root.y < 0.5f) feet_world.y = head.y - offsets::kDefaultHeight;

    Vec3 screen_head{};
    Vec3 screen_feet{};
    bool ok_head = WorldToScreen(camera, head, screen_head);
    bool ok_feet = WorldToScreen(camera, feet_world, screen_feet);

    auto& info = cached.info;
    info.instance = reinterpret_cast<uintptr_t>(self);
    info.root = root;
    info.head = head;
    info.screen_head = screen_head;
    info.screen_feet = screen_feet;
    info.distance = Dist(camera_pos, head);
    info.valid = ok_head && ok_feet && screen_head.z > 0.0f && screen_feet.z > 0.0f &&
                 std::isfinite(screen_head.x) && std::isfinite(screen_head.y) &&
                 std::isfinite(screen_feet.x) && std::isfinite(screen_feet.y);
    info.is_local = g_config.ignore_local && info.distance < g_config.local_exclude;

    if (info.name[0] == '\0') {
        std::wstring wname = GetNameStr(self);
        if (!wname.empty()) {
            WideCharToMultiByte(CP_UTF8, 0, wname.c_str(), static_cast<int>(wname.size()),
                                info.name, sizeof(info.name) - 1, nullptr, nullptr);
            info.name[sizeof(info.name) - 1] = '\0';
        }
    }
}

static void __fastcall HookUpdate(void* self) {
    if (g_orig_update) g_orig_update(self);
    ProcessEntity(self);
}

void CheatInstallGameHook() {
    if (g_game_hook_installed || g_game_hook_failed || !g_game_hook_target) return;
    MH_STATUS status = MH_CreateHook(g_game_hook_target, reinterpret_cast<void*>(&HookUpdate),
                                     reinterpret_cast<void**>(&g_orig_update));
    if (status != MH_OK) {
        g_game_hook_failed = true;
        Log("MH_CreateHook failed: %d", static_cast<int>(status));
        return;
    }
    MH_STATUS enable = MH_EnableHook(g_game_hook_target);
    g_game_hook_installed = true;
    g_game_hook_enabled = (enable == MH_OK);
    if (enable != MH_OK) g_game_hook_failed = true;
    Log("hook wyf.Update created, enable=%d", static_cast<int>(enable));
}

void CheatSetGameHook(bool enable) {
    if (!g_game_hook_installed || g_game_hook_failed || !g_game_hook_target) return;
    if (enable == g_game_hook_enabled) return;
    MH_STATUS status = enable ? MH_EnableHook(g_game_hook_target) : MH_DisableHook(g_game_hook_target);
    if (status == MH_OK) g_game_hook_enabled = enable;
    Log("game hook %s: %d", enable ? "enable" : "disable", static_cast<int>(status));
}

static std::vector<EntityInfo> Snapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    ULONGLONG now = GetTickCount64();
    std::vector<EntityInfo> result;
    result.reserve(g_entities.size());

    for (auto it = g_entities.begin(); it != g_entities.end();) {
        if (now - it->second.last_seen > offsets::kStaleMs) {
            it = g_entities.erase(it);
            continue;
        }
        result.push_back(it->second.info);
        ++it;
    }
    return result;
}

static void RunAimbot(const std::vector<EntityInfo>& entities) {
    if (!g_config.aimbot) return;
    if (!(GetAsyncKeyState(g_config.aim_key) & 0x8000)) return;

    ImVec2 display = ImGui::GetIO().DisplaySize;
    float center_x = display.x * 0.5f;
    float center_y = display.y * 0.5f;
    float best_score = FLT_MAX;
    float target_x = 0.0f;
    float target_y = 0.0f;
    bool found = false;

    for (const EntityInfo& entity : entities) {
        if (entity.is_local || !entity.valid) continue;
        if (entity.distance > g_config.max_distance) continue;

        float sx = entity.screen_head.x;
        float sy = display.y - entity.screen_head.y;
        float dx = sx - center_x;
        float dy = sy - center_y;

        float score;
        if (g_config.aim_mode == 0) {
            score = dx * dx + dy * dy;
            if (score > g_config.aim_fov * g_config.aim_fov) continue;
        } else {
            score = entity.distance;
        }

        if (score < best_score) {
            best_score = score;
            target_x = sx;
            target_y = sy;
            found = true;
        }
    }

    if (!found) return;

    float smooth = std::max(g_config.aim_smooth, 1.0f);
    float move_x = (target_x - center_x) / smooth;
    float move_y = (target_y - center_y) / smooth;
    move_x = std::clamp(move_x, -40.0f, 40.0f);
    move_y = std::clamp(move_y, -40.0f, 40.0f);

    static float acc_x = 0.0f;
    static float acc_y = 0.0f;
    acc_x += move_x;
    acc_y += move_y;
    LONG dx = static_cast<LONG>(acc_x);
    LONG dy = static_cast<LONG>(acc_y);
    acc_x -= static_cast<float>(dx);
    acc_y -= static_cast<float>(dy);
    if (dx == 0 && dy == 0) return;

    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &input, sizeof(input));
}

static const char* KeyName(int vk) {
    switch (vk) {
        case VK_LBUTTON: return "Mouse Left";
        case VK_RBUTTON: return "Mouse Right";
        case VK_MBUTTON: return "Mouse Middle";
        case VK_XBUTTON1: return "Mouse 4";
        case VK_XBUTTON2: return "Mouse 5";
        case VK_INSERT: return "Insert";
        case VK_DELETE: return "Delete";
        case VK_HOME: return "Home";
        case VK_END: return "End";
        case VK_PRIOR: return "Page Up";
        case VK_NEXT: return "Page Down";
        case VK_SPACE: return "Space";
        case VK_TAB: return "Tab";
        case VK_SHIFT: return "Shift";
        case VK_CONTROL: return "Ctrl";
        case VK_MENU: return "Alt";
        case VK_ESCAPE: return "Escape";
        case VK_CAPITAL: return "Caps Lock";
        case VK_NUMLOCK: return "Num Lock";
        case VK_SCROLL: return "Scroll Lock";
        case VK_PAUSE: return "Pause";
        default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        static char buf[8];
        std::snprintf(buf, sizeof(buf), "F%d", vk - VK_F1 + 1);
        return buf;
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        static char buf[2] = { 0, 0 };
        buf[0] = static_cast<char>(vk);
        return buf;
    }
    static char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%02X", vk);
    return buf;
}

static void ApplyStyle() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = 8.0f;
    s.ChildRounding = 6.0f;
    s.FrameRounding = 4.0f;
    s.PopupRounding = 4.0f;
    s.ScrollbarRounding = 6.0f;
    s.GrabRounding = 4.0f;
    s.TabRounding = 4.0f;
    s.WindowPadding = ImVec2(14.0f, 12.0f);
    s.FramePadding = ImVec2(10.0f, 6.0f);
    s.ItemSpacing = ImVec2(10.0f, 8.0f);
    s.WindowBorderSize = 1.0f;
    s.FrameBorderSize = 0.0f;

    ImVec4* c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.06f, 0.06f, 0.09f, 0.96f);
    c[ImGuiCol_ChildBg] = ImVec4(0.08f, 0.08f, 0.12f, 0.90f);
    c[ImGuiCol_PopupBg] = ImVec4(0.08f, 0.08f, 0.12f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.22f, 0.20f, 0.35f, 0.80f);
    c[ImGuiCol_FrameBg] = ImVec4(0.12f, 0.12f, 0.18f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.16f, 0.28f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.24f, 0.20f, 0.38f, 1.00f);
    c[ImGuiCol_TitleBg] = ImVec4(0.08f, 0.07f, 0.13f, 1.00f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.12f, 0.10f, 0.22f, 1.00f);
    c[ImGuiCol_Button] = ImVec4(0.18f, 0.15f, 0.30f, 1.00f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.28f, 0.22f, 0.48f, 1.00f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.36f, 0.28f, 0.62f, 1.00f);
    c[ImGuiCol_CheckMark] = ImVec4(0.55f, 0.42f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrab] = ImVec4(0.55f, 0.42f, 1.00f, 1.00f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.68f, 0.55f, 1.00f, 1.00f);
    c[ImGuiCol_Header] = ImVec4(0.20f, 0.17f, 0.34f, 1.00f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.28f, 0.22f, 0.48f, 1.00f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.36f, 0.28f, 0.62f, 1.00f);
    c[ImGuiCol_Tab] = ImVec4(0.10f, 0.09f, 0.16f, 1.00f);
    c[ImGuiCol_TabHovered] = ImVec4(0.28f, 0.22f, 0.48f, 1.00f);
    c[ImGuiCol_TabActive] = ImVec4(0.22f, 0.18f, 0.38f, 1.00f);
    c[ImGuiCol_Text] = ImVec4(0.92f, 0.92f, 0.96f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.50f, 0.50f, 0.58f, 1.00f);
    c[ImGuiCol_Separator] = ImVec4(0.22f, 0.20f, 0.35f, 0.80f);
}

static bool Toggle(const char* label, bool* value) {
    ImGui::PushID(label);
    const float height = ImGui::GetFrameHeight();
    const float width = height * 1.8f;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton("##toggle", ImVec2(width, height));
    if (pressed) *value = !*value;

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 bg = *value ? IM_COL32(120, 80, 255, 255) : IM_COL32(55, 55, 68, 255);
    const ImU32 knob = IM_COL32(240, 240, 248, 255);
    draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), bg, height * 0.5f);
    const float knob_x = *value ? pos.x + width - height * 0.5f : pos.x + height * 0.5f;
    draw->AddCircleFilled(ImVec2(knob_x, pos.y + height * 0.5f), height * 0.34f, knob);

    ImGui::SameLine(0.0f, 8.0f);
    const float text_y = pos.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, text_y));
    ImGui::TextUnformatted(label);
    ImGui::PopID();
    return pressed;
}

static void Keybind(const char* label, int* key) {
    ImGui::PushID(label);
    char buf[64];
    if (g_capturing == key) {
        std::snprintf(buf, sizeof(buf), "Press a key...");
    } else {
        std::snprintf(buf, sizeof(buf), "%s", KeyName(*key));
    }
    if (ImGui::Button(buf, ImVec2(150.0f, 0.0f))) {
        g_capturing = key;
    }
    ImGui::SameLine();
    ImGui::TextUnformatted(label);
    ImGui::PopID();
}

static void DrawMenu() {
    if (!g_menu_open) return;

    ImGui::SetNextWindowSize(ImVec2(520.0f, 430.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60.0f, 60.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("ROB RUN // build 27650318", &g_menu_open, ImGuiWindowFlags_NoCollapse);

    ImGui::TextColored(ImVec4(0.55f, 0.42f, 1.0f, 1.0f), "ROB RUN");
    ImGui::SameLine();
    ImGui::TextDisabled("build %s", offsets::kBuildId);
    ImGui::SameLine(ImGui::GetWindowWidth() - 110.0f);
    ImGui::TextDisabled("%.0f FPS", ImGui::GetIO().Framerate);
    ImGui::Separator();

    if (ImGui::BeginTabBar("##tabs")) {
        if (ImGui::BeginTabItem("Visuals")) {
            Toggle("ESP", &g_config.esp);
            ImGui::BeginDisabled(!g_config.esp);
            Toggle("Box", &g_config.draw_box);
            Toggle("Snapline", &g_config.draw_snapline);
            Toggle("Name", &g_config.draw_name);
            Toggle("Distance", &g_config.draw_distance);
            Toggle("Head circle", &g_config.draw_head_circle);
            ImGui::ColorEdit4("ESP color", g_config.esp_color,
                              ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
            ImGui::SliderFloat("Max distance", &g_config.max_distance, 10.0f, 1000.0f, "%.0f m");
            Toggle("Ignore local player", &g_config.ignore_local);
            ImGui::BeginDisabled(!g_config.ignore_local);
            ImGui::SliderFloat("Local exclude", &g_config.local_exclude, 0.5f, 10.0f, "%.1f m");
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Aimbot")) {
            Toggle("Aimbot", &g_config.aimbot);
            ImGui::BeginDisabled(!g_config.aimbot);
            const char* modes[] = { "Crosshair (FOV)", "Nearest distance" };
            ImGui::Combo("Target mode", &g_config.aim_mode, modes, IM_ARRAYSIZE(modes));
            ImGui::SliderFloat("Aim FOV", &g_config.aim_fov, 20.0f, 400.0f, "%.0f px");
            ImGui::SliderFloat("Aim smooth", &g_config.aim_smooth, 1.0f, 20.0f, "%.1f");
            Keybind("Aim key", &g_config.aim_key);
            Toggle("Draw FOV circle", &g_config.draw_fov);
            ImGui::ColorEdit4("FOV color", g_config.fov_color,
                              ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar);
            ImGui::EndDisabled();
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Settings")) {
            Keybind("Menu key", &g_config.menu_key);
            Keybind("Panic key", &g_config.panic_key);
            ImGui::Separator();
            if (ImGui::Button("Panic - disable all", ImVec2(180.0f, 0.0f))) {
                g_config.esp = false;
                g_config.aimbot = false;
                g_menu_open = false;
                SaveConfig(g_config);
            }
            ImGui::Separator();
            if (ImGui::Button("Save config", ImVec2(180.0f, 0.0f))) {
                SaveConfig(g_config);
                Log("config saved");
            }
            ImGui::SameLine();
            if (ImGui::Button("Reload config", ImVec2(180.0f, 0.0f))) {
                LoadConfig(g_config);
                Log("config reloaded");
            }
            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem("Info")) {
            ImGui::Text("Entities: %d", CheatEntityCount());
            ImGui::Text("FPS: %.0f", ImGui::GetIO().Framerate);
            ImGui::Text("GameAssembly: 0x%p", reinterpret_cast<void*>(CheatGameAssemblyBase()));
            ImGui::Separator();
            ImGui::TextWrapped("User-mode overlay. EAC is kernel-level; no guarantee of safety.");
            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::Separator();
    ImGui::TextDisabled("%s Menu  |  F1 ESP  |  F2 Aimbot  |  %s Panic",
                        KeyName(g_config.menu_key), KeyName(g_config.panic_key));
    ImGui::End();
}

void CheatHotkeys() {
    if (g_capturing) {
        if (GetAsyncKeyState(VK_ESCAPE) & 0x8000) {
            g_capturing = nullptr;
        } else {
            for (int vk = 1; vk < 256; ++vk) {
                if (vk == VK_LBUTTON) continue;
                if (GetAsyncKeyState(vk) & 0x8000) {
                    *g_capturing = vk;
                    g_capturing = nullptr;
                    break;
                }
            }
        }
        return;
    }

    if (GetAsyncKeyState(g_config.menu_key) & 1) {
        g_menu_open = !g_menu_open;
        if (!g_menu_open) SaveConfig(g_config);
    }
    if (GetAsyncKeyState(VK_F1) & 1) g_config.esp = !g_config.esp;
    if (GetAsyncKeyState(VK_F2) & 1) g_config.aimbot = !g_config.aimbot;
    if (GetAsyncKeyState(g_config.panic_key) & 1) {
        g_config.esp = false;
        g_config.aimbot = false;
        g_menu_open = false;
        SaveConfig(g_config);
    }
    CheatSetGameHook(g_menu_open || g_config.esp || g_config.aimbot);
}

void CheatDraw() {
    static bool style_applied = false;
    if (!style_applied) {
        ApplyStyle();
        style_applied = true;
    }

    DrawMenu();

    ImVec2 display = ImGui::GetIO().DisplaySize;
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    std::vector<EntityInfo> entities = Snapshot();

    if (g_config.esp) {
        ImU32 color = ImGui::ColorConvertFloat4ToU32(
            ImVec4(g_config.esp_color[0], g_config.esp_color[1], g_config.esp_color[2], g_config.esp_color[3]));

        for (const EntityInfo& entity : entities) {
            if (entity.is_local || !entity.valid) continue;
            if (entity.distance > g_config.max_distance) continue;

            ImVec2 head(entity.screen_head.x, display.y - entity.screen_head.y);
            ImVec2 feet(entity.screen_feet.x, display.y - entity.screen_feet.y);
            float height = feet.y - head.y;
            if (height < 4.0f || height > display.y * 2.0f) continue;
            float width = height * 0.45f;

            if (g_config.draw_box) {
                draw->AddRect(ImVec2(head.x - width * 0.5f, head.y),
                              ImVec2(head.x + width * 0.5f, feet.y),
                              color, 0.0f, 0, 1.5f);
            }
            if (g_config.draw_snapline) {
                draw->AddLine(ImVec2(display.x * 0.5f, display.y),
                              ImVec2(head.x, feet.y), color, 1.2f);
            }
            if (g_config.draw_head_circle) {
                draw->AddCircle(ImVec2(head.x, head.y), std::max(height * 0.08f, 2.0f),
                                IM_COL32(255, 80, 80, 255), 12, 1.5f);
            }
            if (g_config.draw_name && entity.name[0] != '\0') {
                draw->AddText(ImVec2(head.x - width * 0.5f, head.y - 16.0f),
                              IM_COL32(255, 255, 255, 255), entity.name);
            }
            if (g_config.draw_distance) {
                char text[32];
                std::snprintf(text, sizeof(text), "%.0f m", entity.distance);
                draw->AddText(ImVec2(head.x - width * 0.5f, feet.y + 2.0f),
                              IM_COL32(255, 255, 255, 255), text);
            }
        }
    }

    if (g_config.aimbot && g_config.draw_fov) {
        ImVec2 center(display.x * 0.5f, display.y * 0.5f);
        ImU32 fov_color = ImGui::ColorConvertFloat4ToU32(
            ImVec4(g_config.fov_color[0], g_config.fov_color[1], g_config.fov_color[2], g_config.fov_color[3]));
        draw->AddCircle(center, g_config.aim_fov, fov_color, 64, 1.0f);
    }

    RunAimbot(entities);
}

int CheatEntityCount() {
    std::lock_guard<std::mutex> lock(g_mutex);
    ULONGLONG now = GetTickCount64();
    int count = 0;
    for (const auto& kv : g_entities) {
        if (now - kv.second.last_seen <= offsets::kStaleMs) ++count;
    }
    return count;
}

uintptr_t CheatGameAssemblyBase() {
    return g_game_assembly_base;
}

void CheatInit() {
    LogInit();
    Log("cheat init");
    LoadConfig(g_config);

    HMODULE game_assembly = nullptr;
    while (!(game_assembly = GetModuleHandleA(XS("GameAssembly.dll")))) {
        Sleep(250);
    }

    g_game_assembly_base = reinterpret_cast<uintptr_t>(game_assembly);
    bool il2cpp_ok = InitIl2Cpp();
    Log("GameAssembly base=0x%p il2cpp=%d", reinterpret_cast<void*>(game_assembly), il2cpp_ok ? 1 : 0);

    g_game_hook_target = reinterpret_cast<char*>(game_assembly) + offsets::kWyfUpdateRva;
    Log("game hook deferred");
}
