# Skyrim SE/AE development port

Implemented on 2026-09-21. This is a development build awaiting in-game
validation, with one SKSE DLL targeting the explicit runtime list in
[`Runtime.h`](../src/skyrim/Runtime.h): 1.5.97, eleven 1.6 releases, and
1.7.99/1.7.104. Future patches are rejected by the plugin's load function.

## Integration

`src/skyrim/Plugin.cpp` supplies SKSE query/load/version exports, reads the exact
runtime's Address Library, and installs hooks after SKSE's PostLoad message.
The bounded reader supports compressed V1/V2 and dense V5 libraries. It checks
the runtime, executable name, pointer size, counts, required IDs and arithmetic.
Hook installation also checks image bounds, memory readability, executable
targets and the music call opcode. Failed installation rolls back saved patches.

The MainMenu PostDisplay hook draws a fullscreen D3D11 texture before the engine
draws its Scaleform menu. Message hooks start/stop sessions and track the loading
screen and console. SKSE load/new-game messages also stop playback. The window
input adapter forwards configured keys only during the menu session, with the
console closed. Renderer::End handles GPU cleanup after leaving the menu.

The renderer compiles small shaders with D3DCompiler, uploads BGRA rows using
the actual mapped pitch, forces opaque video alpha, and restores the graphics
state it changes. It retains no game backbuffer or render-target view. On a
resolution change the media session restarts at the new target size. A GDI text
card displays configured controls and the selected media.

`MenuPlayback` supplies selection, failed-file fallback, looping, next/stop,
volume, matching or random soundtracks, and original-audio switching. FFmpeg,
XAudio2, selectable scaling (Bicubic, Spline36, Lanczos, Bilinear, FastBilinear,
Area, Point), HDR tone mapping, recursive discovery and focus gating are
shared with Fallout 4. Main-menu entry refreshes the video catalog. Frames carry
a session generation so stopped/replaced videos cannot be presented again.
Audio requests and their generations are published together under a mutex.

Fallout 4's native Bink integration remains in `mmvp_fallout4`. The Skyrim DLL
does not link that adapter or require a Bink carrier. Its installer is separate
from the Fallout 4 FOMOD. No ESP, ESL, SWF, BIK or BK2 is included.

## Validation

The local Windows cross-build uses the repository's pinned Containerfile,
clang-cl/MSVC libraries and fresh vcpkg dependencies in `build/skyrim-windows`.
Reusing dependencies from a different MSVC runtime failed to link; a fresh,
consistent build resolved that environment problem without compatibility shims.

Completed checks:

- Built the Skyrim DLL and the OG/NG/AE Fallout 4 DLLs and both installer types.
- Checked all SKSE exports, the 0x350-byte metadata layout, V5 flag and all
  fourteen runtime entries in the actual DLL. Checked all F4SE exports too.
- Address-reader tests pass natively and as a Windows executable under Wine.
  They cover V1/V2/V5 decoding and reject mismatched, missing and truncated data.
- Real Address Library fixtures resolve every required ID for 1.5.97,
  1.6.353/629/1130/1170/1179, and 1.7.99/104. These are address-resolution tests,
  not game launches. Other allowlisted versions still need equivalent fixtures.
- The installed 1.7.104 SkyrimSE.exe has the expected main/loading/console
  vtable entries and Renderer::End location. Both music sites contain the
  expected E8 calls, to the same engine query function.
- The Windows D3D11 test passes under Wine 11.17: padded BGRA upload, alpha,
  fullscreen pixel readback, viewport/topology restoration, unchanged render
  target, help rendering, cleanup and reinitialization at a different size.
- Existing aspect-layout and scaler smoke tests (all seven scaling algorithms and
  HDR tone mapping) pass under Wine.
- Generated H.264/MP4, HEVC/MKV and VP9/WebM samples decode successfully; AAC and
  Opus audio samples decode successfully. These are small codec smoke tests,
  not performance measurements or synchronized playback measurements.

The menu integration smoke executable exercises the actual controller and
decoder using a synthetic MPEG-4 fixture: empty/broken media, recursive Unicode
paths, first-frame delivery, looping, stop/restart, resize, volume and rapid
menu transitions. See `tools/MenuPlaybackSmoke.cpp` and `tools/fixtures`.

Windows CI builds and runs the runtime, renderer, menu, layout and scaler
smoke tests, validates both packages, and uploads the Skyrim artifact separately.
The workflow changes have not yet run on GitHub Actions.

## Remaining in-game validation and limitations

No Skyrim runtime has been launched with this DLL during this implementation.
The installed 1.7.104 game supplied binary/address evidence; SKSE is not installed
in that game directory. Existing game files have not been changed.

Before a stable release, exercise 1.5.97, representative early/late 1.6 releases,
GOG and 1.7.104 in game: visible/clickable menu layering; synchronized embedded
and external audio; controls and console; load/new game; return to menu; quit;
alt-tab/minimize/restore; display changes; and repeated menu visits. Check common
menu replacers and renderer/upscaler mods independently. Wine smoke tests do not
establish Skyrim/Proton compatibility.

## Enderal SE

Checked 2026-10-30 against an installed Enderal SE v2.1.4.4 (Steam). Its
`SkyrimSE.exe` is byte-identical (SHA-1 2f784a18...) to the Skyrim SE 1.7.104
executable, and it bundles `version-1-5-97-0.bin` plus `versionlib` files for
1.6.640/659/1130/1170/1179 and 1.7.99/104 under `Data/SKSE/Plugins`. Address
resolution and the runtime allowlist therefore apply unchanged; no Enderal-specific
code is needed. Original Enderal (32-bit Skyrim LE) is out of scope.
Enderal ships its own `startmenu.swf`, `EnderalSE.dll`, `SkyrimRedirector.dll`
and `EngineFixes.dll`. Whether its menu background hides the D3D11 draw, and
whether those plugins conflict, are open in-game questions.

## Unlisted runtimes

The allowlist in `Runtime.h` is the set of versions with address evidence; it is no
longer a hard limit. `IsModernLine` (1.6.629 and later, incl. 1.7+) lets unlisted AE
releases through when `AllowUnlistedRuntimes=1` (default): they use the AE Address
Library IDs and the +0x2A/+0x2DD music call layout, SKSE already loads the DLL there
via its Address Library version-independence flag, and `Install()` still verifies
image bounds, vtable and music-call opcodes and rolls back on failure. Address
Library IDs are per edition and the music call offsets are inside functions, so a
new release whose layout changes still needs those updated and tested.

## Static check of the 1.6.1170 executable

2026-10-30: the unpacked 1.6.1170 `SkyrimSE.exe` (from another local project's runtime
fixtures) was checked against Enderal's bundled `versionlib-1-6-1170-0.bin` (V2). All
seven required IDs resolve; MainMenu/LoadingMenu vtable slots 4 and 6 and the Console
slot 4 point into executable code; `Renderer::End` has the same prologue shape as
1.7.104; both music sites hold an `E8` call at +0x2A/+0x2DD to the same target. This is
binary evidence only. In-game validation so far covers 1.7.104 alone.

## Startup loading screen

Verified in game 2026-10-30 (Skyrim SE 1.7.104, Proton). At boot, Skyrim shows its
loading screen (emblem and spinner), hides it, and does not draw the main menu for
about 2.2 seconds; during that time neither the main menu's PostDisplay, the frame-end
hook, nor a swap-chain Present hook (never called) runs. Drawing only from the main
menu therefore left the emblem on screen. MMVP now follows PO3: the first loading
menu starts the session and `LoadingMenu::PostDisplay` draws the video after the
menu's own content, covering the emblem; the same session continues into the main
menu. The hold-last-frame period shows video instead of the emblem. Later loading
screens (load/new game, quit to menu) are unchanged.

Current deliberate limits:

- Software decoding/scaling under Proton; D3D11VA/D3D12VA/DXVA2 on Windows is untested.
- Fit (default) or center-crop fill, looping and manual next; no stretch mode, playback
  chance, automatic playlist advance or play-once mode yet.
- No Skyrim BK2 video integration. Bink 1 for the x86 games remains separate work.
- Video restarts after a render-size change. Media probing can briefly block the
  menu thread when starting or choosing an uncached file.
- Backspace is pause/resume (via `PlaybackGate::SetUserPaused`), not stop. Vanilla menu
  music stays gated for the whole session: the engine exposes no call to stop music
  once it starts, and an earlier stop-and-release design left it audible under a later
  Next (in-game report 2026-10-30).
- Music suppression affects the game's startup/return music queries. On stop or
  total decode failure, normal future queries are restored; an already suppressed
  vanilla theme may not restart until the menu is reopened.
- PO3 Main Menu Video is a conflicting alternative. The adapter disables itself
  when a known MainMenuVideo DLL is loaded; enable only one player per profile.

## Build and install

Use the existing Windows CMake/vcpkg setup, then:

```sh
cmake --build build/windows --config Release --target package_mod package_skyrim
```

Linux container builds use `MMVP_CONTAINER_ENGINE=docker scripts/build.sh` when
Docker is the installed engine. The script copies both archives to `dist`.
Skyrim install instructions and the complete runtime list are in
[`package/skyrim/README.md`](../package/skyrim/README.md).

## Primary references

- [Official SKSE runtime downloads and source](https://skse.silverlock.org/).
- [PO3 Main Menu Video source reviewed at ec692f0](https://github.com/powerof3/MainMenuVideo/tree/ec692f0745972ba3b381e2b1df5c4c56218ee8e0),
  particularly its menu hooks and music-call offsets.
- [CommonLibSSE engine declarations](https://github.com/powerof3/CommonLibSSE),
  [CommonLibSSE-NG](https://github.com/CharmedBaryon/CommonLibSSE-NG), and the
  [CommonLibVR revision supplying local fixtures](https://github.com/alandtse/CommonLibVR/tree/e7863a71523a2896c92ea9d3105c0d121dcdba0d).
- [libxse shared Address Library definitions](https://github.com/libxse/commonlib-shared).

These projects supplied ABI, address and format references. Their player or
renderer implementations are not linked into this plugin.
