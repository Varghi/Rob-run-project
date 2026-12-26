#include "il2cpp.h"
#include "obf.h"
#include <windows.h>

Il2CppApi g_il2cpp{};

template <typename T>
static bool ResolveExport(HMODULE mod, const char* name, T& out) {
    out = reinterpret_cast<T>(GetProcAddress(mod, name));
    return out != nullptr;
}

bool InitIl2Cpp() {
    HMODULE mod = GetModuleHandleA(XS("GameAssembly.dll"));
    if (!mod) return false;

    bool ok = true;
    ok &= ResolveExport(mod, XS("il2cpp_domain_get"), g_il2cpp.domain_get);
    ok &= ResolveExport(mod, XS("il2cpp_domain_get_assemblies"), g_il2cpp.domain_get_assemblies);
    ok &= ResolveExport(mod, XS("il2cpp_assembly_get_image"), g_il2cpp.assembly_get_image);
    ok &= ResolveExport(mod, XS("il2cpp_image_get_name"), g_il2cpp.image_get_name);
    ok &= ResolveExport(mod, XS("il2cpp_class_from_name"), g_il2cpp.class_from_name);
    ok &= ResolveExport(mod, XS("il2cpp_class_get_method_from_name"), g_il2cpp.class_get_method_from_name);
    ok &= ResolveExport(mod, XS("il2cpp_runtime_invoke"), g_il2cpp.runtime_invoke);
    ok &= ResolveExport(mod, XS("il2cpp_object_unbox"), g_il2cpp.object_unbox);
    return ok;
}

Il2CppClass* FindClass(const char* namespaze, const char* name) {
    if (!g_il2cpp.domain_get || !g_il2cpp.domain_get_assemblies ||
        !g_il2cpp.assembly_get_image || !g_il2cpp.class_from_name) {
        return nullptr;
    }

    Il2CppDomain* domain = g_il2cpp.domain_get();
    if (!domain) return nullptr;

    size_t count = 0;
    const Il2CppAssembly** assemblies = g_il2cpp.domain_get_assemblies(domain, &count);
    if (!assemblies) return nullptr;

    for (size_t i = 0; i < count; ++i) {
        const Il2CppImage* image = g_il2cpp.assembly_get_image(assemblies[i]);
        if (!image) continue;
        Il2CppClass* klass = g_il2cpp.class_from_name(image, namespaze, name);
        if (klass) return klass;
    }
    return nullptr;
}
