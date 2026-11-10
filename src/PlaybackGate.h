#pragma once

namespace PlaybackGate
{
    // The game adapter supplies this; the media worker never reads engine memory.
    void SetBorderlessMode(bool enabled) noexcept;
    // Viewer-requested pause (Pause/Resume key); freezes video and audio together.
    void SetUserPaused(bool paused) noexcept;
    [[nodiscard]] bool MayAdvance();
}
