#include "ixion/editor/PlaySessionController.h"

namespace ixion {

bool PlaySessionController::StartInMemoryPlay(const Scene& editScene,
                                              const SceneSerializationMetadata& meta,
                                              std::string* outError) noexcept {
    if (m_state == PlaySessionState::Playing) {
        if (outError != nullptr) {
            *outError = "Play session is already active.";
        }
        return false;
    }

    std::string snapshot{};
    if (!SerializeSceneToString(editScene, snapshot, &meta, outError)) {
        return false;
    }

    Scene cloned{};
    if (!CloneScene(editScene, cloned)) {
        if (outError != nullptr) {
            *outError = "Failed to clone editing scene for ephemeral play session.";
        }
        return false;
    }

    m_editSnapshot = std::move(snapshot);
    m_savedMeta    = meta;
    m_playScene    = std::move(cloned);
    m_state        = PlaySessionState::Playing;

    if (outError != nullptr) {
        outError->clear();
    }
    return true;
}

bool PlaySessionController::StopInMemoryPlay(Scene& editScene,
                                             SceneSerializationMetadata* outMeta,
                                             std::string* outError) noexcept {
    if (m_state != PlaySessionState::Playing) {
        if (outError != nullptr) {
            *outError = "No active play session to stop.";
        }
        return false;
    }

    SceneSerializationMetadata restoredMeta{};
    if (!DeserializeSceneFromString(m_editSnapshot, editScene, &restoredMeta, outError)) {
        return false;
    }

    // Preserve meshPrimitiveKinds mapping that was captured when entering Play mode
    restoredMeta.meshPrimitiveKinds = m_savedMeta.meshPrimitiveKinds;
    if (outMeta != nullptr) {
        *outMeta = std::move(restoredMeta);
    }

    m_playScene.GetRegistry().clear();
    m_editSnapshot.clear();
    m_savedMeta = SceneSerializationMetadata{};
    m_state     = PlaySessionState::Editing;

    if (outError != nullptr) {
        outError->clear();
    }
    return true;
}

bool PlaySessionController::WritePlaySnapshotFile(const std::filesystem::path& snapshotPath,
                                                  const Scene& editScene,
                                                  const SceneSerializationMetadata& meta,
                                                  std::string* outError) const noexcept {
    return SaveSceneToFile(snapshotPath, editScene, &meta, outError);
}

} // namespace ixion
