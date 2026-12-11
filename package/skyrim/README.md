# Main Menu Video Player for Skyrim

Development build. The runtime adapters require in-game validation before a
stable release. See the repository's validation notes for completed checks.

## Installation

1. Install SKSE for your exact Skyrim executable and the matching Address Library
   for SKSE Plugins. Skyrim 1.7 uses Address Library's newer V5 format.
2. Install this archive with MO2/Vortex, or copy its contents into Skyrim's Data
   directory. The DLL belongs in `Data/SKSE/Plugins`.
3. Put ordinary videos in `Data/MainMenuVideos`; optionally put soundtracks in
   `Data/MainMenuAudio`. Both directories support subfolders.
4. Launch through SKSE. Enable only one main-menu video player at a time.

This development DLL targets these SKSE runtimes:

- 1.5.97
- 1.6.317, 1.6.318, 1.6.323, 1.6.342, 1.6.353, 1.6.629, 1.6.640,
  1.6.659 (GOG), 1.6.1130, 1.6.1170, 1.6.1179 (GOG)
- 1.7.99 and 1.7.104

Newer 1.6/1.7 releases than these are attempted automatically when their Address
Library is installed (`AllowUnlistedRuntimes=1` in the INI; set 0 to allow only the
tested versions above). Each hook site is verified before patching and rolled back on
any mismatch, and a warning is logged. Skyrim 1.5.x other than 1.5.97, Legendary Edition,
VR, Game Pass, and Epic are not targets of this build.

## Enderal: Forgotten Stories (Special Edition)

Enderal SE 2.1.4.x runs on the stock Skyrim SE executable (1.7.104 in the tested
install) and already ships SKSE and the matching Address Library files in
`Data/SKSE/Plugins`, so no extra downloads are needed. Install this archive into
Enderal's own `Data` folder (a separate Enderal profile in MO2) and launch through
`skse64_loader.exe`. Original Enderal (the Skyrim LE version) is not supported.
Enderal replaces `startmenu.swf`, so menu layering is untested; see the validation
notes before relying on it.

## Playback

The video starts on Skyrim's first startup loading screen and carries on into the main menu.

FFmpeg decodes ordinary media into a D3D11 texture drawn behind the menu controls.
There is no Bink 2 carrier, ESP, SWF replacement, or bundled video. BK2 video
playback is not included in this Skyrim build.

MP4, MKV, AVI, MOV, WebM, WMV, and MPEG containers are accepted. Actual playback
depends on the codec inside the file. Decoding and scaling currently run on the
CPU. Videos are fitted to the menu frame with black bars if their shape differs
(`VideoFit=Fill` crops to fill instead); Bicubic, Spline36,
Lanczos, Bilinear, FastBilinear, Area and Point resizing are configurable
(Bilinear and FastBilinear are lighter, for slower CPUs), and HDR videos are tone mapped to SDR. Changing the render
resolution restarts the video. A video that cannot be played is skipped, with the
reason shown on the controls card and written to the log.

Videos loop. Tab selects another random video; Backspace pauses/resumes. Page Up/Down adjust volume. N chooses a
dedicated soundtrack; M toggles between it and embedded audio when both exist.
These controls are inactive outside the main menu and while the console is open.

Backspace pauses and resumes the video and its audio together; the last frame
stays on screen. The vanilla menu music stays muted while MMVP is active (Skyrim
cannot stop that music once it starts). Exhausting invalid files releases the mute;
a previously suppressed vanilla theme may not restart until the menu is reopened.

To keep Skyrim's own menu music instead, set `PlayVideoAudio=0` in the INI: the video
then plays silently and the vanilla music is left alone. (Skyrim's music and a video's
audio can't be mixed under one mute switch, so it is one or the other.)

A matching basename in MainMenuAudio overrides embedded audio. Otherwise the
video keeps its embedded audio, or a silent video selects a random soundtrack.
A decodable same-name XWM beside the video is also accepted as an override when
no dedicated track was selected.

Settings and logs are beside the DLL: `MainMenuVideoPlayer.ini` and
`MainMenuVideoPlayer.log`. Set `HelpMilliseconds=0` to hide the controls card.

## Requirements and validation

Windows 10 or later, Direct3D 11, and the Microsoft Visual C++ v14 x64 runtime
are the initial platform target. Standalone renderer and decoder tests run under
Wine; actual Skyrim under Wine/Proton still needs testing.
The supplied runtime allowlist and successful builds do not establish in-game
compatibility with every menu, upscaler, or renderer mod.

Engine ABI and address references were checked against SKSE64, CommonLibSSE-NG,
CommonLibSSE, and powerofthree's Main Menu Video. MMVP supplies its own media,
Address Library reader, controller, and D3D11 renderer implementations.
