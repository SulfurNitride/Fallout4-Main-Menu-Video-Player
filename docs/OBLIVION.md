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
resetting its own textures, so there is no D3D9 code. One picture is taken per tile refresh
(when the tile at 0,0 is requested, or in `BinkWait` for the menu movie) so all tiles match.
Until the first frame decodes, tiles are held black; with no playable video the original movie
runs. A controls card is composited into the top-left of the frame (`HelpCard`). The input router
subclasses the `Oblivion` window class.

Decompilation reference: [tes4decomp-public](https://github.com/surdno/tes4decomp-public); its
"PC1.2.1" addresses match the Steam 1.2.0416 executable (checked by bytes, 2026-12-11).

- **Frame rate.** `Movie::Pass` (0x004106C0) refreshes the tiles only when `BinkWait` reports a
  frame as due, which capped videos at the movie's rate (29.97 fps for the original). For the
  menu movie `BinkWait` now reports a frame as due exactly when the picture changed, so videos
  play at their own rate. The intro logo keeps Bink's timing, because `Movie::Play` runs it until
  its frame count is reached; its length is the carrier's (5 s with the packaged one).
- **No wasted Bink decode.** While our frames replace a movie, `BinkDoFrame` is skipped (Bink's
  own frame-skip pattern: `BinkNextFrame` without `BinkDoFrame`). If the original picture is
  needed again (every video failed mid-session), `BinkGoto` rebuilds the decoder state first.
- **Credits.** The credits menu plays `CreditsMenu.bik` with `MoviePlayer::Pause`, which pauses
  (`BinkPause`) rather than closes the menu movie. The plugin then freezes video and audio
  (`PlaybackGate::SetEnginePaused`) and gives the menu music back until the movie resumes. The
  intro logo is played the same way and is exempt, since it shows our video.
- **Carrier.** The package ships the Fallout 4 black carrier (Bink 1, 3840x2160, 60 fps, 300
  frames) as both `Map loop.bik` and `Oblivion iv logo.bik`. The vanilla movies are 1280x720 at
  29.97 fps, and the menu's textures take the movie's size (`Create_Bink_textures` in
  `Movie::PlayBackground`). One size for both keeps the video from restarting when the logo hands
  over to the loop.

A session starts at the first frame request of either movie and ends once the menu movie has
stayed closed for 1.5 seconds (a watchdog thread). The game closes and at once reopens the menu
movie around a D3D9 device reset (`Main::ResetDeviceCallback`, 0x00405440, e.g. alt-tab), so a
reset keeps the current video. Loading a save stops the movie from `LoadingMenu`.

## Menu music

Oblivion's menu music is a separate system. The setting `fMainMenuMusicVolume:Audio` is a
`{value, name pointer}` defaults table in `.data` (0xB16188), but the live setting storage could
not be located: no object points at the name, and the table keeps the defaults rather than the
INI value. Instead the plugin hooks `ole32!CoCreateInstance`, remembers the newest DirectShow
filter graph's `IBasicAudio` and sets its volume to -10000 (silent) each frame while a video with
audio plays, restoring the saved volume afterward. Confirmed in game.
`PlayVideoAudio=0` keeps the music and plays the video silently.

## Limits

- Picture resolution is the menu movie's (3840x2160 with the packaged carrier), not the screen's.
- A 4GB (Large Address Aware) patch is required: 4K buffers in Bink, the game's movie textures and
  the decoder do not fit reliably in unpatched 32-bit Oblivion's 2 GB. Untested without it.
- Not yet exercised in game: the `BinkWait`/`BinkDoFrame`/`BinkPause` hooks and the 4K carrier
  (credits, alt-tab and returning to the menu in particular).
- Only Oblivion 1.2.0416 (OBSE version constant `0x010201A0`; OBSE encodes the build number
  unshifted). Oblivion Remastered is a different game.
- Needs the 32-bit Visual C++ 2015-2022 runtime.
- Intro replacement: the intro movie's baked-in "Oblivion IV" logo animation is not shown.
- Menu music muting still goes through DirectShow (`MenuMusic`). The decomp names the clean entry
  point (`MainMenu::PlayMainMenuMusic`, 0x005B5AC0), but the `M` key toggle needs live volume
  control, so the DirectShow approach stays.
