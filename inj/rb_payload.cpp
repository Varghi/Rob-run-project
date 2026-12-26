#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <xmmintrin.h>

#include <cstddef>
#include <cstdint>

#include "../common/rb_ipc.h"

extern "C" int _fltused = 0;

extern "C" void* __cdecl memset(void* dst, int value, size_t size) {
    auto* d = static_cast<unsigned char*>(dst);
    for (size_t i = 0; i < size; ++i) {
        d[i] = static_cast<unsigned char>(value);
    }
    return dst;
}

extern "C" void* __cdecl memcpy(void* dst, const void* src, size_t size) {
    auto* d = static_cast<unsigned char*>(dst);
    const auto* s = static_cast<const unsigned char*>(src);
    for (size_t i = 0; i < size; ++i) {
        d[i] = s[i];
    }
    return dst;
}

namespace {

HWND FindGameWindow();

constexpr size_t kCacheCount = 256;
constexpr uint32_t kHeadResolveMs = 5000;
constexpr uint64_t kStaleMs = 2000;
constexpr float kDefaultHeight = 1.75f;
constexpr float kLocalDistance = 1.5f;
constexpr UINT_PTR kTimerId = 0x52425331u;
constexpr uint32_t kTimerPeriodMs = 100;
constexpr uint32_t kMaxEntityCount = rb::kMaxEntities;
constexpr uint32_t kMaxArrayCount = 4096;
constexpr uintptr_t kXkmkPatchRva = 0x9F504D;
constexpr uint8_t kXkmkPatchBytes[] = {
    0xC6, 0x44, 0x24, 0x40, 0x01, 0x90, 0x90, 0x90, 0x90, 0x90
};

constexpr uint32_t kBoneOffsets[] = {
    0x48, 0x50, 0x58, 0x60, 0x68, 0x70, 0x78, 0x80,
    0x88, 0x90, 0x98, 0xA8, 0xE8, 0x118, 0x120
};

struct Vec3 {
    float x;
    float y;
    float z;
};

struct Il2CppApi {
    void* (*domain_get)();
    void** (*domain_get_assemblies)(void*, size_t*);
    void* (*assembly_get_image)(void*);
    void* (*class_from_name)(void*, const char*, const char*);
    void* (*class_get_method_from_name)(void*, const char*, int);
    void* (*runtime_invoke)(void*, void*, void**, void**);
    void* (*object_unbox)(void*);
    void* (*class_get_type)(void*);
    void* (*type_get_object)(void*);
    uint32_t (*array_length)(void*);
    const char* (*image_get_name)(void*);
    size_t (*image_get_class_count)(void*);
    void* (*image_get_class)(void*, size_t);
    const char* (*class_get_name)(void*);
    const char* (*class_get_namespace)(void*);
    void* (*class_get_methods)(void*, void**);
    const char* (*method_get_name)(void*);
    uint32_t (*method_get_param_count)(void*);
};

struct GameApi {
    Il2CppApi api;

    void* wyf_class;
    void* component_class;
    void* transform_class;
    void* camera_class;
    void* object_class;
    void* resources_class;

    void* get_transform;
    void* get_position;
    void* get_child;
    void* get_child_count;
    void* get_name;
    void* camera_get_main;
    void* world_to_screen;

    void* find_objects_of_type;
    void* find_objects_by_type;
    void* resources_find_all;
    int find_mode;

    void* type_obj;
};

struct StringObject {
    void* klass;
    void* monitor;
    int32_t length;
    wchar_t chars[1];
};

struct Cache {
    void* instance;
    void* root_transform;
    void* head_transform;
    uint64_t head_resolved;
    uint64_t last_seen;
    uint32_t name_ready;
    char name[rb::kEntityNameCap];
};

struct DfsNode {
    void* transform;
    int depth;
};

GameApi g_api;
DfsNode g_dfs_stack[512];
Cache g_cache[kCacheCount];

rb::IpcSnapshot* g_snap = nullptr;
HANDLE g_mapping = nullptr;
DWORD g_pid = 0;
uint32_t g_build_id = 0;
volatile LONG g_ready = 0;

void* g_camera = nullptr;
void* g_camera_transform = nullptr;
Vec3 g_camera_pos = {0.0f, 0.0f, 0.0f};

bool IsFinite(float value) {
    union {
        float f;
        uint32_t u;
    } bits;
    bits.f = value;
    return (bits.u & 0x7F800000u) != 0x7F800000u;
}

float Sqrt(float value) {
    if (value <= 0.0f) {
        return 0.0f;
    }
    const __m128 input = _mm_set_ss(value);
    return _mm_cvtss_f32(_mm_sqrt_ss(input));
}

bool ContainsHead(const wchar_t* value) {
    if (value == nullptr) {
        return false;
    }
    for (int i = 0; value[i] != L'\0'; ++i) {
        if (value[i + 1] == L'\0' || value[i + 2] == L'\0' ||
            value[i + 3] == L'\0') {
            break;
        }
        wchar_t c0 = value[i];
        wchar_t c1 = value[i + 1];
        wchar_t c2 = value[i + 2];
        wchar_t c3 = value[i + 3];
        if (c0 >= L'A' && c0 <= L'Z') c0 = static_cast<wchar_t>(c0 + 32);
        if (c1 >= L'A' && c1 <= L'Z') c1 = static_cast<wchar_t>(c1 + 32);
        if (c2 >= L'A' && c2 <= L'Z') c2 = static_cast<wchar_t>(c2 + 32);
        if (c3 >= L'A' && c3 <= L'Z') c3 = static_cast<wchar_t>(c3 + 32);
        if (c0 == L'h' && c1 == L'e' && c2 == L'a' && c3 == L'd') {
            return true;
        }
    }
    return false;
}

template <typename T>
bool ResolveExport(HMODULE module, const char* name, T& out) {
    FARPROC proc = GetProcAddress(module, name);
    if (proc == nullptr) {
        out = nullptr;
        return false;
    }
    out = reinterpret_cast<T>(proc);
    return true;
}

void* Invoke(void* method, void* obj, void** args) {
    if (method == nullptr || g_api.api.runtime_invoke == nullptr) {
        return nullptr;
    }
    void* exception = nullptr;
    void* result = g_api.api.runtime_invoke(method, obj, args, &exception);
    if (exception != nullptr) {
        return nullptr;
    }
    return result;
}

void* FindClass(const char* namespaze, const char* name) {
    if (g_api.api.domain_get == nullptr ||
        g_api.api.domain_get_assemblies == nullptr ||
        g_api.api.assembly_get_image == nullptr ||
        g_api.api.class_from_name == nullptr) {
        return nullptr;
    }

    void* domain = g_api.api.domain_get();
    if (domain == nullptr) {
        return nullptr;
    }

    size_t count = 0;
    void** assemblies = g_api.api.domain_get_assemblies(domain, &count);
    if (assemblies == nullptr || count == 0) {
        return nullptr;
    }
    if (count > kMaxArrayCount) {
        count = kMaxArrayCount;
    }

    for (size_t i = 0; i < count; ++i) {
        void* assembly = assemblies[i];
        if (assembly == nullptr) {
            continue;
        }
        void* image = g_api.api.assembly_get_image(assembly);
        if (image == nullptr) {
            continue;
        }
        void* klass = g_api.api.class_from_name(image, namespaze, name);
        if (klass != nullptr) {
            return klass;
        }
    }
    return nullptr;
}

bool ResolveApi() {
    g_api.wyf_class = FindClass("", "wyf");
    g_api.component_class = FindClass("UnityEngine", "Component");
    g_api.transform_class = FindClass("UnityEngine", "Transform");
    g_api.camera_class = FindClass("UnityEngine", "Camera");
    g_api.object_class = FindClass("UnityEngine", "Object");

    if (g_api.wyf_class == nullptr || g_api.component_class == nullptr ||
        g_api.transform_class == nullptr || g_api.camera_class == nullptr ||
        g_api.object_class == nullptr) {
        return false;
    }

    if (g_api.api.class_get_method_from_name == nullptr ||
        g_api.api.class_get_type == nullptr ||
        g_api.api.type_get_object == nullptr) {
        return false;
    }

    g_api.get_transform = g_api.api.class_get_method_from_name(
        g_api.component_class, "get_transform", 0);
    g_api.get_position = g_api.api.class_get_method_from_name(
        g_api.transform_class, "get_position", 0);
    g_api.get_child = g_api.api.class_get_method_from_name(
        g_api.transform_class, "GetChild", 1);
    g_api.get_child_count = g_api.api.class_get_method_from_name(
        g_api.transform_class, "get_childCount", 0);
    g_api.get_name = g_api.api.class_get_method_from_name(
        g_api.object_class, "get_name", 0);
    g_api.camera_get_main = g_api.api.class_get_method_from_name(
        g_api.camera_class, "get_main", 0);
    g_api.world_to_screen = g_api.api.class_get_method_from_name(
        g_api.camera_class, "WorldToScreenPoint", 1);

    if (g_api.get_transform == nullptr || g_api.get_position == nullptr ||
        g_api.get_child == nullptr || g_api.get_child_count == nullptr ||
        g_api.get_name == nullptr || g_api.camera_get_main == nullptr ||
        g_api.world_to_screen == nullptr) {
        return false;
    }

    g_api.find_mode = -1;
    g_api.find_objects_of_type = g_api.api.class_get_method_from_name(
        g_api.object_class, "FindObjectsOfType", 1);
    if (g_api.find_objects_of_type != nullptr) {
        g_api.find_mode = 0;
    } else {
        g_api.find_objects_by_type = g_api.api.class_get_method_from_name(
            g_api.object_class, "FindObjectsByType", 2);
        if (g_api.find_objects_by_type != nullptr) {
            g_api.find_mode = 1;
        } else {
            g_api.resources_class = FindClass("UnityEngine", "Resources");
            if (g_api.resources_class != nullptr) {
                g_api.resources_find_all = g_api.api.class_get_method_from_name(
                    g_api.resources_class, "FindObjectsOfTypeAll", 1);
                if (g_api.resources_find_all != nullptr) {
                    g_api.find_mode = 2;
                }
            }
        }
    }
    if (g_api.find_mode < 0) {
        return false;
    }

    void* type = g_api.api.class_get_type(g_api.wyf_class);
    if (type == nullptr) {
        return false;
    }
    g_api.type_obj = g_api.api.type_get_object(type);
    return g_api.type_obj != nullptr;
}

char g_diag[4 * 1024 * 1024];
size_t g_diag_len = 0;

void DiagChar(char c) {
    if (g_diag_len < sizeof(g_diag)) {
        g_diag[g_diag_len++] = c;
    }
}

void DiagText(const char* text) {
    if (text == nullptr) {
        return;
    }
    while (*text != '\0') {
        DiagChar(*text++);
    }
}

void DiagUInt(uint32_t value) {
    char buf[16];
    int n = 0;
    if (value == 0) {
        DiagChar('0');
        return;
    }
    while (value != 0 && n < 16) {
        buf[n++] = static_cast<char>('0' + (value % 10));
        value /= 10;
    }
    while (n > 0) {
        DiagChar(buf[--n]);
    }
}

void DiagHex(uint64_t value) {
    static const char kHex[] = "0123456789ABCDEF";
    DiagText("0x");
    bool started = false;
    for (int shift = 60; shift >= 0; shift -= 4) {
        const unsigned digit =
            static_cast<unsigned>((value >> shift) & 0xFull);
        if (digit != 0 || started || shift == 0) {
            DiagChar(kHex[digit]);
            started = true;
        }
    }
}

bool DiagEquals(const char* text, const char* needle) {
    if (text == nullptr || needle == nullptr) {
        return false;
    }
    size_t i = 0;
    while (needle[i] != '\0') {
        if (text[i] != needle[i]) {
            return false;
        }
        ++i;
    }
    return text[i] == '\0';
}

bool DiagContains(const char* text, const char* needle) {
    if (text == nullptr || needle == nullptr) {
        return false;
    }
    for (size_t i = 0; text[i] != '\0'; ++i) {
        size_t j = 0;
        while (needle[j] != '\0' && text[i + j] == needle[j]) {
            ++j;
        }
        if (needle[j] == '\0') {
            return true;
        }
    }
    return false;
}

void DumpAntiCheatSurface() {
    Il2CppApi& api = g_api.api;
    if (api.domain_get == nullptr || api.domain_get_assemblies == nullptr ||
        api.assembly_get_image == nullptr || api.image_get_name == nullptr ||
        api.image_get_class_count == nullptr ||
        api.image_get_class == nullptr || api.class_get_name == nullptr ||
        api.class_get_namespace == nullptr ||
        api.class_get_methods == nullptr || api.method_get_name == nullptr ||
        api.method_get_param_count == nullptr) {
        return;
    }

    g_diag_len = 0;
    void* domain = api.domain_get();
    size_t assembly_count = 0;
    void** assemblies = api.domain_get_assemblies(domain, &assembly_count);
    for (size_t a = 0; a < assembly_count && assemblies != nullptr; ++a) {
        void* image = api.assembly_get_image(assemblies[a]);
        if (image == nullptr) {
            continue;
        }
        const char* image_name = api.image_get_name(image);
        const size_t class_count = api.image_get_class_count(image);
        DiagText("IMAGE ");
        DiagText(image_name);
        DiagText(" classes=");
        DiagUInt(static_cast<uint32_t>(class_count));
        DiagChar('\n');
        const bool core_image =
            DiagContains(image_name, "Core.dll");
        for (size_t c = 0; c < class_count; ++c) {
            void* klass = api.image_get_class(image, c);
            if (klass == nullptr) {
                continue;
            }
            const char* namespaze = api.class_get_namespace(klass);
            const char* name = api.class_get_name(klass);
            const bool trace_class =
                DiagEquals(name, "vuv") || DiagEquals(name, "vuy") ||
                DiagEquals(name, "vub") || DiagEquals(name, "ago") ||
                DiagEquals(name, "adz") || DiagEquals(name, "adg") ||
                DiagEquals(name, "agr") || DiagEquals(name, "axi") ||
                DiagEquals(name, "agq") || DiagEquals(name, "vuw");
            const bool interesting =
                core_image || trace_class ||
                DiagContains(namespaze, "EpicOnline") ||
                DiagContains(namespaze, "AntiCheat") ||
                DiagContains(namespaze, "Game.Global") ||
                DiagContains(namespaze, "Kefir") ||
                DiagContains(name, "Eos") ||
                DiagContains(name, "AntiCheat") ||
                DiagContains(name, "EAC") ||
                DiagContains(name, "Online") ||
                DiagContains(name, "Platform");
            if (!interesting) {
                continue;
            }
            DiagText("image=");
            DiagText(image_name);
            DiagText(" class=");
            DiagText(namespaze);
            DiagText(".");
            DiagText(name);
            DiagChar('\n');
            void* iter = nullptr;
            for (;;) {
                void* method = api.class_get_methods(klass, &iter);
                if (method == nullptr) {
                    break;
                }
                DiagText("  method=");
                DiagText(api.method_get_name(method));
                DiagText(" params=");
                DiagUInt(api.method_get_param_count(method));
                DiagText(" ptr=");
                DiagHex(*reinterpret_cast<uintptr_t*>(method));
                DiagChar('\n');
            }
        }
    }

    HANDLE file = CreateFileW(
        L"C:\\Users\\varghi\\Downloads\\STAR-JB\\robrun-cheat\\out\\il2cpp_dump.txt",
        GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(file, g_diag, static_cast<DWORD>(g_diag_len), &written,
                  nullptr);
        CloseHandle(file);
    }
}

bool ApplyEosAntiCheatBypass(HMODULE game_assembly) {
    if (game_assembly == nullptr) {
        return false;
    }
    auto* target = reinterpret_cast<uint8_t*>(game_assembly) + kXkmkPatchRva;
    DWORD old_protect = 0;
    if (!VirtualProtect(target, sizeof(kXkmkPatchBytes),
                        PAGE_EXECUTE_READWRITE, &old_protect)) {
        return false;
    }
    memcpy(target, kXkmkPatchBytes, sizeof(kXkmkPatchBytes));
    FlushInstructionCache(GetCurrentProcess(), target,
                          sizeof(kXkmkPatchBytes));
    DWORD ignored = 0;
    VirtualProtect(target, sizeof(kXkmkPatchBytes), old_protect, &ignored);
    return true;
}

bool InitIl2Cpp() {
    HMODULE game_assembly = nullptr;
    for (int attempt = 0; attempt < 2000; ++attempt) {
        game_assembly = GetModuleHandleA("GameAssembly.dll");
        if (game_assembly != nullptr) {
            break;
        }
        Sleep(5);
    }
    if (game_assembly == nullptr) {
        return false;
    }

    bool ok = true;
    ok &= ResolveExport(game_assembly, "il2cpp_domain_get",
                        g_api.api.domain_get);
    ok &= ResolveExport(game_assembly, "il2cpp_domain_get_assemblies",
                        g_api.api.domain_get_assemblies);
    ok &= ResolveExport(game_assembly, "il2cpp_assembly_get_image",
                        g_api.api.assembly_get_image);
    ok &= ResolveExport(game_assembly, "il2cpp_class_from_name",
                        g_api.api.class_from_name);
    ok &= ResolveExport(game_assembly, "il2cpp_class_get_method_from_name",
                        g_api.api.class_get_method_from_name);
    ok &= ResolveExport(game_assembly, "il2cpp_runtime_invoke",
                        g_api.api.runtime_invoke);
    ok &= ResolveExport(game_assembly, "il2cpp_object_unbox",
                        g_api.api.object_unbox);
    ok &= ResolveExport(game_assembly, "il2cpp_class_get_type",
                        g_api.api.class_get_type);
    ok &= ResolveExport(game_assembly, "il2cpp_type_get_object",
                        g_api.api.type_get_object);

    g_api.api.array_length = nullptr;
    ResolveExport(game_assembly, "il2cpp_array_length",
                  g_api.api.array_length);

    g_api.api.image_get_name = nullptr;
    g_api.api.image_get_class_count = nullptr;
    g_api.api.image_get_class = nullptr;
    g_api.api.class_get_name = nullptr;
    g_api.api.class_get_namespace = nullptr;
    g_api.api.class_get_methods = nullptr;
    g_api.api.method_get_name = nullptr;
    g_api.api.method_get_param_count = nullptr;
    ResolveExport(game_assembly, "il2cpp_image_get_name",
                  g_api.api.image_get_name);
    ResolveExport(game_assembly, "il2cpp_image_get_class_count",
                  g_api.api.image_get_class_count);
    ResolveExport(game_assembly, "il2cpp_image_get_class",
                  g_api.api.image_get_class);
    ResolveExport(game_assembly, "il2cpp_class_get_name",
                  g_api.api.class_get_name);
    ResolveExport(game_assembly, "il2cpp_class_get_namespace",
                  g_api.api.class_get_namespace);
    ResolveExport(game_assembly, "il2cpp_class_get_methods",
                  g_api.api.class_get_methods);
    ResolveExport(game_assembly, "il2cpp_method_get_name",
                  g_api.api.method_get_name);
    ResolveExport(game_assembly, "il2cpp_method_get_param_count",
                  g_api.api.method_get_param_count);

    if (!ok) {
        return false;
    }
    if (!ApplyEosAntiCheatBypass(game_assembly)) {
        return false;
    }

    HWND game_window = nullptr;
    for (int attempt = 0; attempt < 2000 && game_window == nullptr;
         ++attempt) {
        game_window = FindGameWindow();
        if (game_window == nullptr) {
            Sleep(10);
        }
    }
    if (game_window == nullptr) {
        return false;
    }
    Sleep(100);

    for (int attempt = 0; attempt < 1200; ++attempt) {
        void* domain = g_api.api.domain_get();
        if (domain != nullptr && ResolveApi()) {
            return true;
        }
        Sleep(10);
    }
    return false;
}

void* GetTransform(void* component) {
    if (component == nullptr) {
        return nullptr;
    }
    return Invoke(g_api.get_transform, component, nullptr);
}

bool GetPosition(void* transform, Vec3& out) {
    if (transform == nullptr) {
        return false;
    }
    void* boxed = Invoke(g_api.get_position, transform, nullptr);
    if (boxed == nullptr) {
        return false;
    }
    void* value = g_api.api.object_unbox(boxed);
    if (value == nullptr) {
        return false;
    }
    const auto* floats = static_cast<const float*>(value);
    out.x = floats[0];
    out.y = floats[1];
    out.z = floats[2];
    return IsFinite(out.x) && IsFinite(out.y) && IsFinite(out.z);
}

int32_t GetChildCount(void* transform) {
    if (transform == nullptr) {
        return 0;
    }
    void* boxed = Invoke(g_api.get_child_count, transform, nullptr);
    if (boxed == nullptr) {
        return 0;
    }
    void* value = g_api.api.object_unbox(boxed);
    if (value == nullptr) {
        return 0;
    }
    return *static_cast<const int32_t*>(value);
}

void* GetChild(void* transform, int32_t index) {
    if (transform == nullptr) {
        return nullptr;
    }
    int32_t idx = index;
    void* args[1] = { &idx };
    return Invoke(g_api.get_child, transform, args);
}

bool GetNameWide(void* object, wchar_t* out, uint32_t capacity) {
    if (object == nullptr || out == nullptr || capacity == 0) {
        return false;
    }
    void* result = Invoke(g_api.get_name, object, nullptr);
    if (result == nullptr) {
        return false;
    }
    const auto* string = static_cast<const StringObject*>(result);
    const int32_t length = string->length;
    if (length < 0 || static_cast<uint32_t>(length) >= capacity) {
        return false;
    }
    if (length == 0) {
        out[0] = L'\0';
        return true;
    }
    for (int32_t i = 0; i < length; ++i) {
        out[i] = string->chars[i];
    }
    out[length] = L'\0';
    return true;
}

bool GetNameUtf8(void* object, char* out, size_t capacity) {
    if (out == nullptr || capacity == 0) {
        return false;
    }
    wchar_t wide[260];
    if (!GetNameWide(object, wide, 260)) {
        return false;
    }
    if (wide[0] == L'\0') {
        out[0] = '\0';
        return true;
    }
    const int converted = WideCharToMultiByte(
        CP_UTF8, 0, wide, -1, out, static_cast<int>(capacity),
        nullptr, nullptr);
    if (converted <= 0) {
        out[0] = '\0';
        return false;
    }
    out[capacity - 1] = '\0';
    return true;
}

bool WorldToScreenCamera(void* camera, const Vec3& world, Vec3& screen) {
    if (camera == nullptr) {
        return false;
    }
    Vec3 copy;
    copy.x = world.x;
    copy.y = world.y;
    copy.z = world.z;
    void* args[1] = { &copy };
    void* boxed = Invoke(g_api.world_to_screen, camera, args);
    if (boxed == nullptr) {
        return false;
    }
    void* value = g_api.api.object_unbox(boxed);
    if (value == nullptr) {
        return false;
    }
    const auto* floats = static_cast<const float*>(value);
    screen.x = floats[0];
    screen.y = floats[1];
    screen.z = floats[2];
    return IsFinite(screen.x) && IsFinite(screen.y) && IsFinite(screen.z);
}

bool UpdateCamera() {
    if (g_api.camera_get_main == nullptr) {
        return false;
    }
    void* camera = Invoke(g_api.camera_get_main, nullptr, nullptr);
    if (camera == nullptr) {
        return false;
    }
    if (camera != g_camera || g_camera_transform == nullptr) {
        void* transform = GetTransform(camera);
        if (transform == nullptr) {
            return false;
        }
        g_camera = camera;
        g_camera_transform = transform;
    }
    Vec3 position;
    if (!GetPosition(g_camera_transform, position)) {
        g_camera_transform = nullptr;
        return false;
    }
    g_camera_pos.x = position.x;
    g_camera_pos.y = position.y;
    g_camera_pos.z = position.z;
    return true;
}

void* FindHeadByBones(void* instance) {
    if (instance == nullptr) {
        return nullptr;
    }
    void* best_transform = nullptr;
    float best_y = -3.402823466e+38f;
    const size_t count = sizeof(kBoneOffsets) / sizeof(kBoneOffsets[0]);

    for (size_t i = 0; i < count; ++i) {
        auto* slot = reinterpret_cast<char*>(instance) + kBoneOffsets[i];
        void* transform = *reinterpret_cast<void**>(slot);
        if (transform == nullptr) {
            continue;
        }
        Vec3 position;
        if (!GetPosition(transform, position)) {
            continue;
        }
        if (position.y > best_y) {
            best_y = position.y;
            best_transform = transform;
        }
    }
    return best_transform;
}

void* FindHeadByName(void* root_transform) {
    if (root_transform == nullptr) {
        return nullptr;
    }

    int top = 0;
    g_dfs_stack[top].transform = root_transform;
    g_dfs_stack[top].depth = 0;
    ++top;

    int visited = 0;
    const int stack_cap =
        static_cast<int>(sizeof(g_dfs_stack) / sizeof(g_dfs_stack[0]));
    while (top > 0 && visited < 512) {
        --top;
        DfsNode node = g_dfs_stack[top];
        ++visited;

        if (node.transform != root_transform) {
            wchar_t name[260];
            if (GetNameWide(node.transform, name, 260) && ContainsHead(name)) {
                return node.transform;
            }
        }

        if (node.depth >= 12) {
            continue;
        }

        int32_t child_count = GetChildCount(node.transform);
        if (child_count < 0) {
            child_count = 0;
        }
        if (child_count > 64) {
            child_count = 64;
        }

        for (int32_t i = 0; i < child_count; ++i) {
            void* child = GetChild(node.transform, i);
            if (child != nullptr && top < stack_cap) {
                g_dfs_stack[top].transform = child;
                g_dfs_stack[top].depth = node.depth + 1;
                ++top;
            }
        }
    }
    return nullptr;
}

void* GetEntitiesArray() {
    if (g_api.type_obj == nullptr || g_api.find_mode < 0) {
        return nullptr;
    }

    void* type_arg = g_api.type_obj;
    if (g_api.find_mode == 0) {
        void* args[1] = { &type_arg };
        return Invoke(g_api.find_objects_of_type, nullptr, args);
    }
    if (g_api.find_mode == 1) {
        int32_t sort_mode = 0;
        void* args[2] = { &type_arg, &sort_mode };
        return Invoke(g_api.find_objects_by_type, nullptr, args);
    }
    if (g_api.find_mode == 2) {
        void* args[1] = { &type_arg };
        return Invoke(g_api.resources_find_all, nullptr, args);
    }
    return nullptr;
}

uint32_t GetArrayLength(void* array) {
    if (array == nullptr) {
        return 0;
    }
    if (g_api.api.array_length != nullptr) {
        return g_api.api.array_length(array);
    }
    return *reinterpret_cast<const uint32_t*>(
        reinterpret_cast<const char*>(array) + 0x18);
}

Cache* SelectCache(void* instance, uint64_t now) {
    int fallback = -1;
    int oldest_index = 0;
    uint64_t oldest_seen = 0xFFFFFFFFFFFFFFFFull;

    for (size_t i = 0; i < kCacheCount; ++i) {
        Cache& cache = g_cache[i];
        if (cache.instance == instance) {
            return &cache;
        }
        if (cache.instance == nullptr || cache.last_seen == 0 ||
            now - cache.last_seen > kStaleMs) {
            if (fallback < 0) {
                fallback = static_cast<int>(i);
            }
        }
        if (cache.last_seen < oldest_seen) {
            oldest_seen = cache.last_seen;
            oldest_index = static_cast<int>(i);
        }
    }

    const int index = fallback >= 0 ? fallback : oldest_index;
    Cache& cache = g_cache[index];
    cache.instance = instance;
    cache.root_transform = nullptr;
    cache.head_transform = nullptr;
    cache.head_resolved = 0;
    cache.last_seen = now;
    cache.name_ready = 0;
    for (size_t i = 0; i < rb::kEntityNameCap; ++i) {
        cache.name[i] = '\0';
    }
    return &cache;
}

void ProcessEntity(void* instance, rb::IpcSnapshot* snap,
                   uint32_t& out_count, uint64_t now) {
    Cache* cache = SelectCache(instance, now);
    if (cache == nullptr) {
        return;
    }
    cache->last_seen = now;

    if (cache->root_transform == nullptr) {
        cache->root_transform = GetTransform(instance);
        if (cache->root_transform == nullptr) {
            return;
        }
    }

    Vec3 root;
    if (!GetPosition(cache->root_transform, root)) {
        cache->root_transform = nullptr;
        return;
    }

    if (cache->name_ready == 0) {
        if (GetNameUtf8(instance, cache->name, rb::kEntityNameCap)) {
            cache->name_ready = 1;
        }
    }

    if (cache->head_transform == nullptr ||
        now - cache->head_resolved > kHeadResolveMs) {
        void* head_transform = FindHeadByBones(instance);
        if (head_transform == nullptr) {
            head_transform = FindHeadByName(cache->root_transform);
        }
        cache->head_transform = head_transform;
        cache->head_resolved = now;
    }

    Vec3 head;
    head.x = root.x;
    head.y = root.y;
    head.z = root.z;
    if (cache->head_transform != nullptr) {
        Vec3 head_position;
        if (GetPosition(cache->head_transform, head_position)) {
            head.x = head_position.x;
            head.y = head_position.y;
            head.z = head_position.z;
        } else {
            cache->head_transform = nullptr;
            head.y += kDefaultHeight;
        }
    } else {
        head.y += kDefaultHeight;
    }

    Vec3 feet;
    feet.x = root.x;
    feet.y = root.y;
    feet.z = root.z;
    if (head.y - root.y < 0.5f) {
        feet.y = head.y - kDefaultHeight;
    }

    Vec3 screen_head;
    Vec3 screen_feet;
    const bool ok_head = WorldToScreenCamera(g_camera, head, screen_head);
    const bool ok_feet = WorldToScreenCamera(g_camera, feet, screen_feet);
    if (!ok_head || !ok_feet || screen_head.z <= 0.0f ||
        screen_feet.z <= 0.0f) {
        return;
    }

    const float dx = g_camera_pos.x - head.x;
    const float dy = g_camera_pos.y - head.y;
    const float dz = g_camera_pos.z - head.z;
    const float distance = Sqrt(dx * dx + dy * dy + dz * dz);

    rb::IpcEntity& entity = snap->entities[out_count];
    entity.instance = static_cast<uint64_t>(
        reinterpret_cast<uintptr_t>(instance));
    entity.root.x = root.x;
    entity.root.y = root.y;
    entity.root.z = root.z;
    entity.head.x = head.x;
    entity.head.y = head.y;
    entity.head.z = head.z;
    entity.screen_head.x = screen_head.x;
    entity.screen_head.y = screen_head.y;
    entity.screen_head.z = screen_head.z;
    entity.screen_feet.x = screen_feet.x;
    entity.screen_feet.y = screen_feet.y;
    entity.screen_feet.z = screen_feet.z;
    entity.distance = distance;
    entity.flags = rb::kEntityValid;
    if (distance < kLocalDistance) {
        entity.flags |= rb::kEntityLocal;
    }
    for (size_t i = 0; i < rb::kEntityNameCap; ++i) {
        entity.name[i] = cache->name[i];
    }
    entity.name[rb::kEntityNameCap - 1] = '\0';
    ++out_count;
}

void UpdateEntities(rb::IpcSnapshot* snap) {
    uint32_t out_count = 0;
    if (snap == nullptr) {
        return;
    }

    if (UpdateCamera()) {
        void* array = GetEntitiesArray();
        if (array != nullptr) {
            uint32_t count = GetArrayLength(array);
            if (count > kMaxArrayCount) {
                count = kMaxArrayCount;
            }

            const uint64_t now = GetTickCount64();
            for (uint32_t i = 0; i < count && out_count < kMaxEntityCount; ++i) {
                const auto* slot = reinterpret_cast<const char*>(array) + 0x20 +
                                   static_cast<size_t>(i) * sizeof(void*);
                void* instance = *reinterpret_cast<void* const*>(slot);
                if (instance == nullptr) {
                    continue;
                }
                ProcessEntity(instance, snap, out_count, now);
            }
        }
    }

    snap->count = out_count;
}

void Tick() {
    if (g_snap == nullptr || g_ready == 0) {
        return;
    }

    rb::IpcSnapshot* snap = g_snap;
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(&snap->seq));
    UpdateEntities(snap);
    snap->pid = g_pid;
    snap->build_id = g_build_id;
    snap->tick_ms = static_cast<uint32_t>(GetTickCount64());
    InterlockedIncrement(reinterpret_cast<volatile LONG*>(&snap->seq));
}

void BuildIpcName(wchar_t* out, size_t capacity) {
    if (out == nullptr || capacity == 0) {
        return;
    }

    const wchar_t* prefix = L"Local\\RbkSnap_";
    size_t i = 0;
    while (prefix[i] != L'\0' && i + 1 < capacity) {
        out[i] = prefix[i];
        ++i;
    }

    wchar_t digits[16];
    int digit_count = 0;
    DWORD pid = GetCurrentProcessId();
    if (pid == 0) {
        digits[digit_count++] = L'0';
    } else {
        while (pid != 0 && digit_count < 16) {
            digits[digit_count++] =
                static_cast<wchar_t>(L'0' + (pid % 10));
            pid /= 10;
        }
    }
    while (digit_count > 0 && i + 1 < capacity) {
        out[i++] = digits[--digit_count];
    }
    out[i] = L'\0';
}

bool InitMapping(uint32_t build_id) {
    wchar_t name[64];
    BuildIpcName(name, 64);

    g_pid = GetCurrentProcessId();
    g_build_id = build_id;

    HANDLE mapping = CreateFileMappingW(
        INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
        static_cast<DWORD>(sizeof(rb::IpcSnapshot)), name);
    if (mapping == nullptr) {
        return false;
    }

    void* view = MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE,
                               0, 0, sizeof(rb::IpcSnapshot));
    if (view == nullptr) {
        CloseHandle(mapping);
        return false;
    }

    rb::IpcSnapshot* snap = static_cast<rb::IpcSnapshot*>(view);
    snap->seq = 1;
    snap->magic = rb::kIpcMagic;
    snap->version = rb::kIpcVersion;
    snap->pid = g_pid;
    snap->build_id = g_build_id;
    snap->count = 0;
    snap->tick_ms = 0;
    snap->reserved = 0;
    InterlockedExchange(reinterpret_cast<volatile LONG*>(&snap->seq), 0);

    g_mapping = mapping;
    g_snap = snap;
    return true;
}

VOID CALLBACK TimerProc(HWND, UINT, UINT_PTR, DWORD) {
    Tick();
}

struct EnumWindowContext {
    DWORD pid;
    HWND hwnd;
};

BOOL CALLBACK EnumGameWindowProc(HWND hwnd, LPARAM lparam) {
    auto* context = reinterpret_cast<EnumWindowContext*>(lparam);
    DWORD window_pid = 0;
    GetWindowThreadProcessId(hwnd, &window_pid);
    if (window_pid == context->pid && IsWindowVisible(hwnd) &&
        GetWindow(hwnd, GW_OWNER) == nullptr) {
        context->hwnd = hwnd;
        return FALSE;
    }
    return TRUE;
}

HWND FindGameWindow() {
    EnumWindowContext context;
    context.pid = GetCurrentProcessId();
    context.hwnd = nullptr;
    EnumWindows(EnumGameWindowProc, reinterpret_cast<LPARAM>(&context));
    return context.hwnd;
}

} // namespace

extern "C" DWORD RBEntry(rb::PayloadParams* params) {
    if (params == nullptr) {
        return 0;
    }

    params->status = 0;

    if (!InitIl2Cpp()) {
        params->status = 0x80000001u;
        return 0;
    }

    if (!InitMapping(params->build_id)) {
        params->status = 0x80000002u;
        return 0;
    }

    g_ready = 1;
    HWND game_window = nullptr;
    for (int attempt = 0; attempt < 1500 && game_window == nullptr;
         ++attempt) {
        game_window = FindGameWindow();
        if (game_window == nullptr) {
            Sleep(10);
        }
    }
    if (game_window == nullptr) {
        g_ready = 0;
        if (g_snap != nullptr) {
            UnmapViewOfFile(g_snap);
            g_snap = nullptr;
        }
        if (g_mapping != nullptr) {
            CloseHandle(g_mapping);
            g_mapping = nullptr;
        }
        params->status = 0x80000004u;
        return 0;
    }
    const UINT_PTR timer = SetTimer(
        game_window, kTimerId, kTimerPeriodMs, TimerProc);
    if (timer == 0) {
        g_ready = 0;
        if (g_snap != nullptr) {
            UnmapViewOfFile(g_snap);
            g_snap = nullptr;
        }
        if (g_mapping != nullptr) {
            CloseHandle(g_mapping);
            g_mapping = nullptr;
        }
        params->status = 0x80000003u;
        return 0;
    }

    params->status = 1;
    return 1;
}
