#pragma once

#include "ixion/core/Types.h"
#include "ixion/modulehost/EngineContext.h"

namespace ixion {

inline constexpr u32 kModuleApiVersion = 1;

class IUserModule {
public:
    virtual ~IUserModule() = default;

    virtual u32         GetApiVersion() const noexcept { return kModuleApiVersion; }
    virtual const char* GetName() const noexcept = 0;

    virtual bool OnInit(EngineContext& ctx) noexcept = 0;
    virtual void OnFixedUpdate(EngineContext& ctx, f64 fixedDt) noexcept = 0;
    virtual void OnUpdate(EngineContext& ctx, f64 dt) noexcept = 0;
    virtual void OnShutdown(EngineContext& ctx) noexcept = 0;
};

using CreateModuleFn  = IUserModule* (*)() noexcept;
using DestroyModuleFn = void (*)(IUserModule*) noexcept;

struct ModuleDescriptor {
    u32             apiVersion = kModuleApiVersion;
    const char*     name       = nullptr;
    CreateModuleFn  create     = nullptr;
    DestroyModuleFn destroy    = nullptr;
};

#if defined(_WIN32)
    #define IXION_MODULE_EXPORT __declspec(dllexport)
#else
    #define IXION_MODULE_EXPORT __attribute__((visibility("default")))
#endif

// Helper to build a static descriptor in v0.1.0 while keeping the exact
// create/destroy ABI boundary required for DLL/.so hot-reload in v0.2+/v0.3+.
template <typename TModule>
inline ModuleDescriptor MakeStaticModuleDescriptor(const char* name) noexcept {
    ModuleDescriptor desc{};
    desc.apiVersion = kModuleApiVersion;
    desc.name       = name;
    desc.create     = []() noexcept -> IUserModule* { return new (std::nothrow) TModule(); };
    desc.destroy    = [](IUserModule* ptr) noexcept { delete ptr; };
    return desc;
}

} // namespace ixion