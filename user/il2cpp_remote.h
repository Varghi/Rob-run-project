#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

#include "kvc.h"
#include "remcall.h"

namespace rb {

struct Il2CppApiRemote {
    uint64_t domain_get = 0;
    uint64_t domain_get_assemblies = 0;
    uint64_t assembly_get_image = 0;
    uint64_t image_get_name = 0;
    uint64_t class_from_name = 0;
    uint64_t class_get_method_from_name = 0;
    uint64_t runtime_invoke = 0;
    uint64_t object_unbox = 0;
    uint64_t string_new = 0;
};

class Il2CppRemote {
public:
    Il2CppRemote() = default;
    ~Il2CppRemote();

    Il2CppRemote(const Il2CppRemote&) = delete;
    Il2CppRemote& operator=(const Il2CppRemote&) = delete;

    bool Init(Kvc& kvc, RemoteCall& rc, uint32_t pid);
    void Shutdown();
    bool Ready() const { return ready_; }

    const Il2CppApiRemote& api() const { return api_; }
    uint64_t DataBase() const { return data_; }
    size_t DataSize() const { return data_size_; }

    void ResetArena();
    uint64_t ArenaAlloc(size_t size);
    uint64_t PutBytes(const void* data, size_t size);
    uint64_t PutCString(const char* s);

    bool ReadBytes(uint64_t addr, void* out, size_t size);
    bool ReadU64(uint64_t addr, uint64_t& out);
    bool ReadU32(uint64_t addr, uint32_t& out);
    bool ReadCString(uint64_t addr, std::string& out, size_t max_len = 512);

    bool DomainGet(uint64_t& domain);
    bool DomainGetAssemblies(uint64_t domain, uint64_t& assemblies, uint64_t& count);
    bool AssemblyGetImage(uint64_t assembly, uint64_t& image);
    bool ImageGetName(uint64_t image, std::string& name);

    bool ClassFromName(uint64_t image, const char* namespaze,
                       const char* name, uint64_t& klass);
    bool ClassGetMethodFromName(uint64_t klass, const char* name,
                                int arg_count, uint64_t& method);

    bool RuntimeInvoke(uint64_t method, uint64_t obj,
                       const void* const* arg_data, const size_t* arg_sizes,
                       size_t arg_count, uint64_t& ret, bool* threw = nullptr);

    bool ObjectUnbox(uint64_t obj, uint64_t& value_ptr);

    bool FindClass(const char* namespaze, const char* name, uint64_t& klass);
    bool FindClassMethod(const char* namespaze, const char* klass_name,
                         const char* method_name, int arg_count,
                         uint64_t& method);

private:
    bool ResolveApi(uint64_t game_assembly_base);
    bool Call(uint64_t fn, uint64_t a1, uint64_t a2,
              uint64_t a3, uint64_t a4, uint64_t& ret);

    Kvc* kvc_ = nullptr;
    RemoteCall* rc_ = nullptr;
    uint32_t pid_ = 0;
    uint64_t data_ = 0;
    size_t data_size_ = 0;
    size_t data_used_ = 0;
    Il2CppApiRemote api_{};
    bool ready_ = false;
};

} /* namespace rb */
