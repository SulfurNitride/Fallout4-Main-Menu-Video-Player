# Oblivion development port

Implemented 2026-10-30 for Oblivion 1.2.0416 (Steam) through xOBSE, as a 32-bit DLL
(`src/oblivion/`). It targets the executable's Bink 1 movie path and runs on the shared x86
media core (see PORTING.md). Verified in game so far: video replaces the menu picture, video
audio plays and Oblivion's menu music is muted. Not yet exercised: starting a game, returning
to the menu, alt-tab, other menu mods, a non-16:9 display.

## How it works

Observed with a logging probe on the game's `binkw32.dll` imports (`BinkOpen`, `BinkClose`,
`BinkDoFrame`, `BinkNextFrame`, `BinkWait`, `BinkPause`, `BinkCopyToBufferRect`):

- The menu opens `Map loop.bik` first (paused), plays `Oblivion iv logo.bik` (780 frames at
  60 fps in the tested list), closes it, and resumes the map loop. The loop wraps inside the
  game; it is not closed and reopened.
- The engine pulls every frame as 256x256 tiles with `BinkCopyToBufferRect`, flags `0x3`
  (BINKSURFACE32, BGRA), pitch 1024, into buffers it turns into its own textures: 60 calls per
  2560x1440 frame. The last tile row asks for 256 lines starting at line 1280, past the end
  of a 1440-line picture, so requests must be clamped to the frame as Bink does.

For both movies the plugin fills each requested tile from the shared FFmpeg player
(`MenuPlayback`) instead of Bink's pixels; the game keeps drawing, layering, scaling and
resetting its own textures, so there is no D3D9 code. One decoded frame is taken per game frame
(when the tile at 0,0 is requested) so all tiles match. Until the first frame decodes, tiles are
held black; with no playable video the original movie runs. Bink still decodes the original
movie in the background (an optimization left for later). A controls card is composited into the
top-left of the frame (`HelpCard`). The input router subclasses the `Oblivion` window class.

A session starts at the first tile request of either movie and ends once the menu movie has
stayed closed for 1.5 seconds (a watchdog thread), so a close/reopen would not swap videos.

## Menu music

Oblivion's menu music is a separate system. The setting `fMainMenuMusicVolume:Audio` is a
`{value, name pointer}` defaults table in `.data` (0xB16188), but the live setting storage could
not be located: no object points at the name, and the table keeps the defaults rather than the
INI value. Instead the plugin hooks `ole32!CoCreateInstance`, remembers the newest DirectShow
filter graph's `IBasicAudio` and sets its volume to -10000 (silent) each frame while a video with
audio plays, restoring the saved volume afterward. Confirmed in game.
`PlayVideoAudio=0` keeps the music and plays the video silently.

## Limits

- Picture resolution is the menu movie's (2560x1440 here), not the screen's.
- Only Oblivion 1.2.0416 (OBSE version constant `0x010201A0`; OBSE encodes the build number
  unshifted). Oblivion Remastered is a different game.
- Needs the 32-bit Visual C++ 2015-2022 runtime.
- Intro replacement: the intro movie's baked-in "Oblivion IV" logo animation is not shown.
