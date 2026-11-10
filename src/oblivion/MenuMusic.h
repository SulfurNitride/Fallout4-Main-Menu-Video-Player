#pragma once

// Oblivion streams its menu music through a DirectShow filter graph created with
// CoCreateInstance. To replace it with a video's audio the plugin remembers the newest graph's
// IBasicAudio volume interface and drops its volume to silent, restoring it afterward.
namespace MenuMusic
{
    // Hooks CoCreateInstance so new filter graphs are noticed. Throws if the hook cannot be made.
    void Install();

    // Call every frame while the menu shows: true keeps the game's music silent, false restores it.
    void Set(bool muted);
}
