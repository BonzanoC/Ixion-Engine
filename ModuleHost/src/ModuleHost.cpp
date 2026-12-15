#include "ixion/modulehost/ModuleHost.h"
#include "ixion/core/Log.h"

namespace ixion {

ModuleHost::~ModuleHost() {
    if (m_module != nullptr) {
        IX_LOG_WARN("ModuleHost", "Destroying ModuleHost with an active module; destroying instance without OnShutdown.");
        if (m_descriptor.destroy != nullptr) {
            m_descriptor.destroy(m_module);
        }
        m_module      = nullptr;
        m_initialized = false;
    }
}

bool ModuleHost::LoadAndInit(const ModuleDescriptor& descriptor, EngineContext& ctx) noexcept {
    if (IsLoaded()) {
        IX_LOG_ERROR("ModuleHost", "A module ('%s') is already loaded. Unload it before loading another.",
                     GetLoadedModuleName());
        return false;
    }

    if (!ctx.IsValid()) {
        IX_LOG_ERROR("ModuleHost", "Cannot initialize module: EngineContext is incomplete.");
        return false;
    }

    if (descriptor.create == nullptr || descriptor.destroy == nullptr) {
        IX_LOG_ERROR("ModuleHost", "Invalid ModuleDescriptor: create/destroy function pointers are required.");
        return false;
    }

    if (descriptor.apiVersion != kModuleApiVersion) {
        IX_LOG_ERROR("ModuleHost", "Module API version mismatch: descriptor=%u, host=%u.",
                     descriptor.apiVersion, kModuleApiVersion);
        return false;
    }

    IUserModule* instance = descriptor.create();
    if (instance == nullptr) {
        IX_LOG_ERROR("ModuleHost", "Module factory returned nullptr.");
        return false;
    }

    if (instance->GetApiVersion() != kModuleApiVersion) {
        IX_LOG_ERROR("ModuleHost", "Module instance API version mismatch: module=%u, host=%u.",
                     instance->GetApiVersion(), kModuleApiVersion);
        descriptor.destroy(instance);
        return false;
    }

    m_descriptor = descriptor;
    m_module     = instance;

    if (!m_module->OnInit(ctx)) {
        IX_LOG_ERROR("ModuleHost", "Module '%s' failed during OnInit.",
                     m_module->GetName() ? m_module->GetName() : "Unnamed");
        m_descriptor.destroy(m_module);
        m_module      = nullptr;
        m_descriptor  = {};
        m_initialized = false;
        return false;
    }

    m_initialized = true;
    IX_LOG_INFO("ModuleHost", "Module '%s' loaded and initialized (API v%u).",
                GetLoadedModuleName(), kModuleApiVersion);
    return true;
}

void ModuleHost::StepFixedUpdate(EngineContext& ctx, f64 fixedDt) noexcept {
    if (m_initialized && m_module != nullptr) {
        m_module->OnFixedUpdate(ctx, fixedDt);
    }
}

void ModuleHost::StepUpdate(EngineContext& ctx, f64 dt) noexcept {
    if (m_initialized && m_module != nullptr) {
        m_module->OnUpdate(ctx, dt);
    }
}

void ModuleHost::ShutdownAndUnload(EngineContext& ctx) noexcept {
    if (m_module == nullptr) {
        return;
    }

    const char* name = GetLoadedModuleName();
    if (m_initialized) {
        m_module->OnShutdown(ctx);
    }

    if (m_descriptor.destroy != nullptr) {
        m_descriptor.destroy(m_module);
    }

    m_module      = nullptr;
    m_descriptor  = {};
    m_initialized = false;
    IX_LOG_INFO("ModuleHost", "Module '%s' shut down and unloaded cleanly.", name);
}

const char* ModuleHost::GetLoadedModuleName() const noexcept {
    if (m_module != nullptr && m_module->GetName() != nullptr) {
        return m_module->GetName();
    }
    if (m_descriptor.name != nullptr) {
        return m_descriptor.name;
    }
    return "None";
}

} // namespace ixion