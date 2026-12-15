#pragma once

#include "ixion/modulehost/IUserModule.h"

namespace ixion {

class ModuleHost {
public:
    ModuleHost() = default;
    ~ModuleHost();

    ModuleHost(const ModuleHost&) = delete;
    ModuleHost& operator=(const ModuleHost&) = delete;

    bool LoadAndInit(const ModuleDescriptor& descriptor, EngineContext& ctx) noexcept;
    void StepFixedUpdate(EngineContext& ctx, f64 fixedDt) noexcept;
    void StepUpdate(EngineContext& ctx, f64 dt) noexcept;
    void ShutdownAndUnload(EngineContext& ctx) noexcept;

    bool        IsLoaded() const noexcept { return m_module != nullptr && m_initialized; }
    const char* GetLoadedModuleName() const noexcept;

private:
    ModuleDescriptor m_descriptor{};
    IUserModule*     m_module      = nullptr;
    bool             m_initialized = false;
};

} // namespace ixion