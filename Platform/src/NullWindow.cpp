#include "NullWindow.h"
#include "ixion/core/Log.h"

namespace ixion {

NullWindow::NullWindow(const WindowDesc& desc) noexcept
    : m_width(desc.width)
    , m_height(desc.height)
    , m_open(true)
{
    IX_LOG_INFO("Platform", "NullWindow (Headless) initialized (%ux%u)", m_width, m_height);
}

void NullWindow::PollEvents(InputState& input) noexcept {
    input.BeginFrame();
}

bool NullWindow::ConsumeResizedFlag() noexcept {
    const bool flag = m_resized;
    m_resized = false;
    return flag;
}

NativeWindowHandle NullWindow::GetNativeHandle() const noexcept {
    NativeWindowHandle handle{};
    handle.backend = WsiBackend::Headless;
    return handle;
}

} // namespace ixion