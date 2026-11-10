# Ports to Skyrim, New Vegas, Fallout 3, and Oblivion

Initial assessment: 2026-09-21, against Fallout 4 MMVP commit `3b74a55`.
Status: Skyrim SE/AE now has a development implementation; see
[Skyrim implementation and validation](SKYRIM.md). The remaining games are
research targets. Build checks do not establish in-game compatibility.

## Scope decisions (2026-10-30)

Original Enderal (Skyrim LE based) and Morrowind are out of scope for now.
Enderal Special Edition runs on the Skyrim SE executable and is covered by the
Skyrim adapter; see [SKYRIM.md](SKYRIM.md).

## Target order

The working scope assumes Skyrim SE/AE and original Oblivion. Skyrim Legendary
Edition, Skyrim VR, and Oblivion Remastered need separate target decisions.

| Order | Target | Proposed integration | Main work |
| --- | --- | --- | --- |
| 1 | Skyrim SE/AE | SKSE64, x64, D3D11 presentation | Connect the existing player to Skyrim's menu lifecycle and a background texture. |
| 2 | Fallout: New Vegas | xNVSE, x86, D3D9 presentation | Establish the 32-bit media build, menu hooks, and texture upload/reset handling. |
| 3 | Fallout 3 | FOSE, x86, D3D9 presentation | Reuse validated media/rendering components with separate FO3 runtime and menu integration. |
| 4 | Original Oblivion | xOBSE, x86, D3D9 presentation | Integrate Oblivion's menu background, music, input, and lifecycle. |

This order is an engineering recommendation, not an estimate of equal effort.
FNV and FO3 still require separate plugins and verified hooks. The exact supported
executables must be selected and checked before enabling a runtime in a release.
FOSE's official site specifically documents the compatibility step required for
Steam Fallout 3 1.7.0.4; supporting FOSE does not automatically support that
unmodified executable. [FOSE runtime documentation](https://fose.silverlock.org/)

## x86 shared core (2026-10-30)

The shared media core (`mmvp_core`: FFmpeg decode, XAudio2, scaling, controller) and its
smoke tests now build for 32-bit x86 with clang-cl in a Linux container:
`MMVP_CONTAINER_ENGINE=docker scripts/build-x86.sh` (outputs in `build/x86-windows`).
`Containerfile.x86` adds an x86 MSVC/SDK sysroot at `/opt/msvc-x86`, copied by default from
an existing image that already holds one (see the file's header for alternatives). The
layout, menu, decode, scaler and audio smoke tests link as PE32; layout and menu pass under
Wine. Game adapters are still x64-only and are skipped when `CMAKE_SIZEOF_VOID_P` is 4.

What 32-bit needed: an x86 triplet and toolchain (`/clang:-msse2` baseline, since clang-cl's
32-bit default has no SSE2 for zimg's intrinsics); FFmpeg built with `--disable-inline-asm`
(the CABAC inline asm needs more registers than a PIC i686 build has; the nasm asm stays);
MinHook's two x86 sources get `#include <intrin.h>` for `__movsb`/`__stosb` (and
`CompatIntrinsics.cpp` is x64-only); the zimg and vcpkg manifests accept x86.

Not yet audited for the smaller address space: frame buffer sizes (a 3840x2160 BGRA frame is
33 MB), queue depth, and Spline36's memory use. D3D9 menu sizes are far smaller, but bound
them before shipping.

## Oblivion status

Working in game (2026-10-30): see [OBLIVION.md](OBLIVION.md).

## Menu integration findings per game

- **Fallout: New Vegas and Fallout 3** (static background; `bStaticMenuBackground=1`): the main
  menu background is a texture, `textures\interface\main\main_background.dds`, drawn by the
  menu's tile UI (`main_menu.xml`, `sMainMenuBackground=main_background`). No Bink is involved
  after the intro. Candidate approaches: draw the video where the background draw call is
  (D3D9 device hook, identify the call by that texture), or overwrite that texture's contents
  per frame. Needs engine work and in-game validation either way.
- **Oblivion**: implemented; the engine pulls `Map loop.bik` as 256x256 tiles through
  `BinkCopyToBufferRect`, which the adapter fills from the shared player.
- All three run through xNVSE/FOSE/xOBSE (x86, D3D9). xNVSE's `PluginAPI.h` is already in
  another local project.

## Existing Skyrim implementation

powerofthree's Main Menu Video already supports ordinary formats, randomized
selection, playback modes, and hotkeys. Its description lists possible choppy
playback with some MKV/HEVC media; it is not a Bink-only player.
[Author's description](https://www.nexusmods.com/skyrimspecialedition/mods/160238?tab=description)

The upstream source inspected at commit
`ec692f0745972ba3b381e2b1df5c4c56218ee8e0` opens video with OpenCV's `CAP_MSMF`
backend and handles audio through Media Foundation. It also provides useful
references for Skyrim menu transitions and D3D11 integration.
[Video player](https://github.com/powerof3/MainMenuVideo/blob/ec692f0745972ba3b381e2b1df5c4c56218ee8e0/src/VideoPlayer.cpp),
[menu lifecycle](https://github.com/powerof3/MainMenuVideo/blob/ec692f0745972ba3b381e2b1df5c4c56218ee8e0/src/Manager.cpp),
[renderer](https://github.com/powerof3/MainMenuVideo/blob/ec692f0745972ba3b381e2b1df5c4c56218ee8e0/src/ImGui/Renderer.cpp).

MMVP's reason to port is its existing FFmpeg decoding path, dedicated soundtrack
library, matching audio selection, and scaling features. Decoder availability
and performance must be measured with the actual builds and sample files; a new
port cannot promise every codec or smoother playback simply by using FFmpeg.

## Reuse and extraction

Keep one source tree with a shared Windows media library and separate game
adapters. Produce a separate install package for each game.

| Current component | Porting action |
| --- | --- |
| `VideoPlayer`, `FfmpegSupport`, `AudioOutput` | Reuse FFmpeg and XAudio2 playback. Replace the native-video lifecycle vocabulary with explicit start/stop session operations. |
| `FrameScaler`, `VideoScaling`, `VideoLayout`, `VideoFrame` | Reuse frame conversion and layout. Define pixel format, alpha, pitch, and ownership for texture consumers. |
| `MediaLibrary`, `MainMenuMedia` | Reuse media discovery and audio matching. Separate FO4 carrier detection and native-format capabilities. |
| `BinkHook` | Keep the FO4 native integration. Extract its video selection, stop/next commands, soundtrack switching, and help state into a shared playback controller. |
| `Plugin`, `F4SEMinimal`, `EngineSettings` | Supply per-game entry points, runtime checks, menu/music handling, and engine settings. |
| `InputRouter`, `PlaybackGate` | Separate window discovery, input commands, and focus policy from FO4 window names and engine settings. |
| `Config`, `Log`, packaging | Resolve paths for each extender and ship only settings implemented by that game adapter. |

The Skyrim implementation separates FO4 hooks and engine settings into
`mmvp_fallout4`. `mmvp_core` supplies Windows media playback, input routing and
focus policy; the adapter supplies its window class and borderless state.
Skyrim uses `MenuPlayback`; Fallout 4 retains its existing native-Bink controller.

Fallout 4's presentation depends on `bink2w64.dll`, a stable
`MainMenuLoop.bk2` carrier, and FO4-specific Bink structure assumptions. These
must stay in the FO4 adapter. The other games need their own verified rendering
path; renaming DLL exports or changing a carrier filename is insufficient.

Native BIK/BK2 playback is a separate capability. Existing BK2 video support uses
Fallout 4's native Bink library. Do not advertise equivalent support on another
game until that game's available decoder, API, and actual files are validated.

The user's Bink clarification concerns Bink **2** specifically. The installed
original Oblivion, FNV and FO3 executables are x86 and use Bink 1 (`binkw32.dll`).
Oblivion's shipped INI points its menu at `Map loop.bik`; the installed FNV/FO3
INIs select static menu backgrounds. Oblivion may therefore be a useful first
x86 Bink 1 adapter. This is separate from Skyrim's ordinary-video texture path,
which uses neither a Bink 1 nor Bink 2 carrier.

## First implementation milestone

1. Extract the shared playback controller and game services while preserving
   the current FO4 adapter. Build all three existing FO4 runtime variants and
   run the relevant existing smoke tools after the extraction.
2. Add a Skyrim plugin for one verified SE/AE executable first. Connect menu
   start/stop events to the shared decoder and display one MP4 with synchronized
   audio. Verify background placement while the actual menu remains visible and
   usable; a fullscreen draw at Present alone does not establish correct layering.
3. Add next/stop/volume controls, soundtrack selection, and focus behavior.
   Verify loading a save, starting a new game, returning to the menu, and quitting.
4. Validate further Skyrim runtimes and package the Skyrim build. Compare a
   small codec sample set before expanding claimed format support.
5. Build the shared media dependencies for x86, then establish the FNV renderer
   and adapter. Port FO3 and Oblivion after the shared x86 path is demonstrated.

The current manifest explicitly requires `windows & x64`; the Linux cross-toolchain,
triplets, and CI are also x64-specific. An x86 build needs its own dependency
configuration and output directories. Audit frame-size arithmetic and bound
decode buffers and scaling memory for the older games' smaller address space.

For the D3D9 ports, release and recreate the appropriate GPU resources around
device resets and restore renderer state after drawing. Menu layering and input
must be validated independently in each game. The extender sources provide
starting points, not interchangeable layouts:
[xNVSE](https://github.com/xNVSE/NVSE),
[xOBSE renderer definitions](https://github.com/llde/xOBSE/blob/master/obse/obse/NiRenderer.h).

## Playable-port acceptance

- Video renders behind functional menu controls with synchronized audio.
- Next, stop, volume, and soundtrack commands work only in the intended menus.
- Menu music is handled correctly and game audio resumes on leaving the menu.
- Empty folders, invalid media, silent video, and unsupported codecs fail safely.
- Loading/new game stops playback; returning to the menu starts a fresh session.
- Alt-tab, minimize/restore, resizing, and relevant renderer resets recover.
- Repeated menu visits release decoder, audio, scaling, and GPU resources.
- Aspect ratios and representative menu/renderer mods are tested in game.

Build and decode smoke checks establish only part of this. Each advertised game
and runtime needs actual in-game validation before it is marked supported.
