#pragma once

#include "recording/RecordingSession.h"
#include <stop_token>

namespace screenshot {

enum class AnimationFormat { Gif, WebP };
struct AnimationOptions { AnimationFormat format; unsigned fps{15}; unsigned maxWidth{1280}; };

/// Export from a finalized local recording without retaining its decoded frames.
HRESULT ExportAnimation(const RecordingArtifact& source, const AnimationOptions& options,
                        const std::filesystem::path& destination, bool overwrite, std::stop_token stop);
HRESULT SaveRecording(const RecordingArtifact& source, const std::filesystem::path& destination, bool overwrite);

}
