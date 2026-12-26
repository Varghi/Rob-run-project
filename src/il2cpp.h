#pragma once
#include <cstddef>
#include <cstdint>

struct Il2CppClass;
struct Il2CppImage;
struct Il2CppAssembly;
struct Il2CppDomain;
struct Il2CppType;
struct Il2CppException;
struct MethodInfo;

struct Il2CppObject {
    void* klass;
    void* monitor;
};

struct Il2CppString {
    Il2CppObject object;
    int32_t length;
    wchar_t chars[1];
};

struct Il2CppApi {
    Il2CppDomain* (*domain_get)();
    const Il2CppAssembly** (*domain_get_assemblies)(const Il2CppDomain* domain, size_t* size);
    const Il2CppImage* (*assembly_get_image)(const Il2CppAssembly* assembly);
    const char* (*image_get_name)(const Il2CppImage* image);
    Il2CppClass* (*class_from_name)(const Il2CppImage* image, const char* namespaze, const char* name);
    const MethodInfo* (*class_get_method_from_name)(Il2CppClass* klass, const char* name, int args_count);
    Il2CppObject* (*runtime_invoke)(const MethodInfo* method, void* obj, void** params, Il2CppException** exc);
    void* (*object_unbox)(Il2CppObject* obj);
};

extern Il2CppApi g_il2cpp;

bool InitIl2Cpp();
Il2CppClass* FindClass(const char* namespaze, const char* name);
