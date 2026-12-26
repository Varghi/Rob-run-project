#include "il2cpp_remote.h"

#include <cstring>
#include <vector>

#include "pe.h"

namespace rb {
namespace {
constexpr size_t kDataSize = 0x10000;
constexpr size_t kMaxInvokeArgs = 16;
constexpr uint64_t kMaxAssemblies = 4096;
}

Il2CppRemote::~Il2CppRemote()
{
    Shutdown();
}

bool Il2CppRemote::ResolveApi(uint64_t game_assembly_base)
{
    api_ = {};

    bool ok = true;
    ok &= FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_domain_get", api_.domain_get);
    ok &= FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_domain_get_assemblies", api_.domain_get_assemblies);
    ok &= FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_assembly_get_image", api_.assembly_get_image);
    ok &= FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_image_get_name", api_.image_get_name);
    ok &= FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_class_from_name", api_.class_from_name);
    ok &= FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_class_get_method_from_name", api_.class_get_method_from_name);
    ok &= FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_runtime_invoke", api_.runtime_invoke);
    ok &= FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_object_unbox", api_.object_unbox);

    if (!FindExport(*kvc_, pid_, game_assembly_base, "il2cpp_string_new", api_.string_new)) {
        api_.string_new = 0;
    }

    return ok;
}

bool Il2CppRemote::Init(Kvc& kvc, RemoteCall& rc, uint32_t pid)
{
    if (ready_) return true;
    if (pid == 0 || !rc.IsReady()) return false;

    kvc_ = &kvc;
    rc_ = &rc;
    pid_ = pid;

    ModuleInfo ga{};
    if (!FindModule(kvc, pid, L"GameAssembly.dll", ga)) {
        kvc_ = nullptr;
        rc_ = nullptr;
        pid_ = 0;
        return false;
    }

    if (!ResolveApi(ga.base)) {
        kvc_ = nullptr;
        rc_ = nullptr;
        pid_ = 0;
        return false;
    }

    uint64_t data = 0;
    if (!kvc.Alloc(pid, kDataSize, &data)) {
        kvc_ = nullptr;
        rc_ = nullptr;
        pid_ = 0;
        return false;
    }

    data_ = data;
    data_size_ = kDataSize;
    data_used_ = 0;
    ready_ = true;
    return true;
}

void Il2CppRemote::Shutdown()
{
    if (ready_ && kvc_ != nullptr && data_ != 0) {
        kvc_->Free(pid_, data_);
    }
    kvc_ = nullptr;
    rc_ = nullptr;
    pid_ = 0;
    data_ = 0;
    data_size_ = 0;
    data_used_ = 0;
    api_ = {};
    ready_ = false;
}

void Il2CppRemote::ResetArena()
{
    data_used_ = 0;
}

uint64_t Il2CppRemote::ArenaAlloc(size_t size)
{
    if (!ready_ || size == 0) return 0;

    size_t aligned = (data_used_ + 7u) & ~static_cast<size_t>(7u);
    if (aligned + size > data_size_) return 0;

    uint64_t addr = data_ + static_cast<uint64_t>(aligned);
    data_used_ = aligned + size;
    return addr;
}

uint64_t Il2CppRemote::PutBytes(const void* data, size_t size)
{
    if (data == nullptr || size == 0) return 0;

    uint64_t addr = ArenaAlloc(size);
    if (addr == 0) return 0;
    if (!kvc_->Write(pid_, addr, data, size)) return 0;
    return addr;
}

uint64_t Il2CppRemote::PutCString(const char* s)
{
    if (s == nullptr) return 0;
    size_t len = std::strlen(s) + 1;
    return PutBytes(s, len);
}

bool Il2CppRemote::ReadBytes(uint64_t addr, void* out, size_t size)
{
    if (!ready_ || out == nullptr || size == 0 || addr == 0) return false;
    return kvc_->Read(pid_, addr, out, size);
}

bool Il2CppRemote::ReadU64(uint64_t addr, uint64_t& out)
{
    return ReadBytes(addr, &out, sizeof(out));
}

bool Il2CppRemote::ReadU32(uint64_t addr, uint32_t& out)
{
    return ReadBytes(addr, &out, sizeof(out));
}

bool Il2CppRemote::ReadCString(uint64_t addr, std::string& out, size_t max_len)
{
    if (!ready_ || addr == 0 || max_len == 0) return false;

    size_t cap = max_len + 1;
    std::vector<char> buf(cap, 0);
    if (!rb::ReadCString(*kvc_, pid_, addr, buf.data(), cap)) return false;

    out.assign(buf.data());
    return true;
}

bool Il2CppRemote::Call(uint64_t fn, uint64_t a1, uint64_t a2,
                        uint64_t a3, uint64_t a4, uint64_t& ret)
{
    if (!ready_ || rc_ == nullptr || fn == 0) return false;
    return rc_->Call(fn, a1, a2, a3, a4, &ret);
}

bool Il2CppRemote::DomainGet(uint64_t& domain)
{
    uint64_t d = 0;
    if (!Call(api_.domain_get, 0, 0, 0, 0, d) || d == 0) return false;
    domain = d;
    return true;
}

bool Il2CppRemote::DomainGetAssemblies(uint64_t domain,
                                       uint64_t& assemblies, uint64_t& count)
{
    uint64_t slot = ArenaAlloc(sizeof(uint64_t));
    if (slot == 0) return false;

    uint64_t zero = 0;
    if (!kvc_->Write(pid_, slot, &zero, sizeof(zero))) return false;

    uint64_t arr = 0;
    if (!Call(api_.domain_get_assemblies, domain, slot, 0, 0, arr) || arr == 0) {
        return false;
    }

    uint64_t n = 0;
    if (!ReadU64(slot, n)) return false;

    assemblies = arr;
    count = n;
    return true;
}

bool Il2CppRemote::AssemblyGetImage(uint64_t assembly, uint64_t& image)
{
    uint64_t img = 0;
    if (!Call(api_.assembly_get_image, assembly, 0, 0, 0, img) || img == 0) {
        return false;
    }
    image = img;
    return true;
}

bool Il2CppRemote::ImageGetName(uint64_t image, std::string& name)
{
    uint64_t ptr = 0;
    if (!Call(api_.image_get_name, image, 0, 0, 0, ptr) || ptr == 0) return false;
    return ReadCString(ptr, name);
}

bool Il2CppRemote::ClassFromName(uint64_t image, const char* namespaze,
                                 const char* name, uint64_t& klass)
{
    if (name == nullptr) return false;

    ResetArena();
    uint64_t ns = PutCString(namespaze != nullptr ? namespaze : "");
    uint64_t nm = PutCString(name);
    if (ns == 0 || nm == 0) return false;

    uint64_t k = 0;
    if (!Call(api_.class_from_name, image, ns, nm, 0, k) || k == 0) return false;

    klass = k;
    return true;
}

bool Il2CppRemote::ClassGetMethodFromName(uint64_t klass, const char* name,
                                          int arg_count, uint64_t& method)
{
    if (klass == 0 || name == nullptr) return false;

    ResetArena();
    uint64_t nm = PutCString(name);
    if (nm == 0) return false;

    uint64_t m = 0;
    uint64_t argc = static_cast<uint64_t>(static_cast<uint32_t>(arg_count));
    if (!Call(api_.class_get_method_from_name, klass, nm, argc, 0, m) || m == 0) {
        return false;
    }

    method = m;
    return true;
}

bool Il2CppRemote::RuntimeInvoke(uint64_t method, uint64_t obj,
                                 const void* const* arg_data,
                                 const size_t* arg_sizes,
                                 size_t arg_count, uint64_t& ret,
                                 bool* threw)
{
    if (threw != nullptr) *threw = false;
    if (method == 0 || arg_count > kMaxInvokeArgs) return false;
    if (arg_count > 0 && (arg_data == nullptr || arg_sizes == nullptr)) return false;

    ResetArena();

    uint64_t exc_slot = ArenaAlloc(sizeof(uint64_t));
    if (exc_slot == 0) return false;

    uint64_t zero = 0;
    if (!kvc_->Write(pid_, exc_slot, &zero, sizeof(zero))) return false;

    uint64_t params_addr = 0;
    if (arg_count > 0) {
        params_addr = ArenaAlloc(arg_count * sizeof(uint64_t));
        if (params_addr == 0) return false;

        for (size_t i = 0; i < arg_count; ++i) {
            if (arg_data[i] == nullptr || arg_sizes[i] == 0) return false;

            uint64_t value_addr = PutBytes(arg_data[i], arg_sizes[i]);
            if (value_addr == 0) return false;

            if (!kvc_->Write(pid_, params_addr + static_cast<uint64_t>(i) * 8,
                             &value_addr, sizeof(value_addr))) {
                return false;
            }
        }
    }

    uint64_t r = 0;
    if (!Call(api_.runtime_invoke, method, obj, params_addr, exc_slot, r)) {
        return false;
    }

    uint64_t exc = 0;
    if (!ReadU64(exc_slot, exc)) return false;

    if (exc != 0) {
        if (threw != nullptr) *threw = true;
        return false;
    }

    ret = r;
    return true;
}

bool Il2CppRemote::ObjectUnbox(uint64_t obj, uint64_t& value_ptr)
{
    if (obj == 0) return false;

    uint64_t p = 0;
    if (!Call(api_.object_unbox, obj, 0, 0, 0, p) || p == 0) return false;

    value_ptr = p;
    return true;
}

bool Il2CppRemote::FindClass(const char* namespaze, const char* name,
                             uint64_t& klass)
{
    if (name == nullptr) return false;

    ResetArena();
    uint64_t ns = PutCString(namespaze != nullptr ? namespaze : "");
    uint64_t nm = PutCString(name);
    if (ns == 0 || nm == 0) return false;

    uint64_t domain = 0;
    if (!DomainGet(domain)) return false;

    uint64_t assemblies = 0;
    uint64_t count = 0;
    if (!DomainGetAssemblies(domain, assemblies, count)) return false;
    if (count == 0 || count > kMaxAssemblies) return false;

    for (uint64_t i = 0; i < count; ++i) {
        uint64_t assembly = 0;
        if (!ReadU64(assemblies + i * 8, assembly) || assembly == 0) continue;

        uint64_t image = 0;
        if (!AssemblyGetImage(assembly, image)) continue;

        uint64_t k = 0;
        if (!Call(api_.class_from_name, image, ns, nm, 0, k)) continue;
        if (k != 0) {
            klass = k;
            return true;
        }
    }

    return false;
}

bool Il2CppRemote::FindClassMethod(const char* namespaze, const char* klass_name,
                                   const char* method_name, int arg_count,
                                   uint64_t& method)
{
    uint64_t klass = 0;
    if (!FindClass(namespaze, klass_name, klass)) return false;
    return ClassGetMethodFromName(klass, method_name, arg_count, method);
}

} /* namespace rb */
