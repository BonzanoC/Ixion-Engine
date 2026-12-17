#pragma once

#include "ixion/core/Types.h"
#include "ixion/engine/Scene.h"
#include "ixion/engine/SceneSerializer.h"

#include <filesystem>
#include <string>

namespace ixion {

enum class PlaySessionState : u8 {
    Editing = 0,
    Playing = 1
};

class PlaySessionController {
public:
    PlaySessionController() = default;

    bool StartInMemoryPlay(const Scene& editScene,
                           const SceneSerializationMetadata& meta,
                           std::string* outError = nullptr) noexcept;

    bool StopInMemoryPlay(Scene& editScene,
                          SceneSerializationMetadata* outMeta = nullptr,
                          std::string* outError = nullptr) noexcept;

    bool WritePlaySnapshotFile(const std::filesystem::path& snapshotPath,
                               const Scene& editScene,
                               const SceneSerializationMetadata& meta,
                               std::string* outError = nullptr) const noexcept;

    PlaySessionState   GetState() const noexcept { return m_state; }
    bool               IsPlaying() const noexcept { return m_state == PlaySessionState::Playing; }
    Scene&             GetPlayScene() noexcept { return m_playScene; }
    const Scene&       GetPlayScene() const noexcept { return m_playScene; }
    const std::string& GetSnapshotText() const noexcept { return m_editSnapshot; }

private:
    PlaySessionState           m_state = PlaySessionState::Editing;
    std::string                m_editSnapshot{};
    SceneSerializationMetadata m_savedMeta{};
    Scene                      m_playScene{};
};

} // namespace ixion
