#pragma once

namespace PlaybackGate
{
    // The game adapter supplies this; the media worker never reads engine memory.
    void SetBorderlessMode(bool enabled) noexcept;
    // Viewer-requested pause (Pause/Resume key); freezes video and audio together.
    void SetUserPaused(bool paused) noexcept;
    // The game paused the movie this session draws into (e.g. Oblivion's credits play over the
    // paused menu movie); freezes video and audio together, independently of the viewer's pause.
    void SetEnginePaused(bool paused) noexcept;
    [[nodiscard]] bool MayAdvance();
}
