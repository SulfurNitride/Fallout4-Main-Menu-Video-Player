# Main Menu Video Player

Main Menu Video Player lets Fallout 4 play your own videos on the main menu. Put your videos in the included folders, start the game through F4SE, and the mod handles the rest.

A Skyrim SE/AE development port is also available as a separate build. See the
[Skyrim installation instructions](package/skyrim/README.md) and
[implementation and validation notes](docs/SKYRIM.md). The instructions below
describe the Fallout 4 package.

## Requirements

- [Fallout 4 Script Extender (F4SE)](https://f4se.silverlock.org/)

The mod does not require or include an ESP/ESL plugin. Fallout 4 `1.11.240` requires F4SE `0.7.9`.

Choose the FOMOD option matching your game:

| Option | Fallout 4 version |
| --- | --- |
| OG | 1.10.163 |
| NG | 1.10.980 or 1.10.984 |
| AE | 1.11.137, 1.11.159, 1.11.169, 1.11.191, 1.11.221, or 1.11.240 |

Address Library is not required.

## Installation

If upgrading from an experimental 0.1.x installation, uninstall the old package and disable `MMVP_WorldScreens.esp` first. An overwrite install cannot remove obsolete ESP, Pip-Boy, or world-screen files.

1. Install the FOMOD with Mod Organizer 2 or another compatible mod manager.
2. Choose the option matching your `Fallout4.exe` version.
3. Let this mod win any conflict for `Video/MainMenuLoop.bk2`.
4. Add your videos to the folders listed below.
5. Launch Fallout 4 through F4SE.

## Video folders

| Folder | Used for |
| --- | --- |
| `Data/MainMenuVideos` | Main-menu videos |
| `Data/MainMenuAudio` | Optional independent main-menu soundtracks |

Both folders support subfolders.

Common formats such as MP4, MKV, AVI, MOV, WebM, WMV, and MPEG are supported, with codecs including H.264, HEVC, VP9 and AV1. The main-menu folder also supports native Fallout 4 BK2 videos.

When `MatchWindowAspect=1`, MMVP looks for a BK2 in `MainMenuVideos` whose aspect ratio matches Fallout's window and uses it as the stable main-menu carrier. This avoids fitting an ultrawide video inside the packaged 16:9 carrier and then having Fallout fit that carrier again. The packaged carrier remains the fallback when no matching BK2 is available, so non-16:9 MP4/MKV-only setups may still be letterboxed by Fallout. Set `MatchWindowAspect=0` if another menu mod already handles aspect correction.

MMVP uses auto-threaded Bicubic scaling by default when a video does not match the presentation dimensions. Set `ScalingAlgorithm` in the INI to change it:

| Value | Use it when |
| --- | --- |
| `Bicubic` (default) | Recommended for most users. |
| `Spline36` | You want the highest-quality resize. It needs more CPU and temporary system memory; all of its resources are released when the main menu closes. |
| `Lanczos` | You want a sharper picture than Bicubic without Spline36's extra memory. Heavier than Bicubic. |
| `Bilinear` | Playback stutters or you have a slower CPU. Lighter than Bicubic with a slightly softer picture. |
| `FastBilinear` | The weakest CPUs. The lightest and softest smooth option. |
| `Area` | A video is larger than the menu and is being shrunk. When a video is being enlarged (the usual case) it looks identical to Bilinear. |
| `Point` | Pixel art or very low-resolution videos. Blocky nearest-neighbour scaling that keeps edges crisp. |

By default (`VideoFit=Fit`) the whole video is shown, with black bars when its aspect ratio differs from the menu's; `VideoFit=Fill` crops it to fill the menu instead. If decoding cannot keep up, MMVP drops late frames instead of falling behind the audio, and records a note in the log suggesting a lighter option.

HDR videos (HDR10/PQ and HLG) are converted to SDR automatically, because Fallout's menu is SDR-only. This does not depend on your display. Set `HdrToneMapping=0` to show them unconverted.

## Unsupported videos

If a video cannot be played (a corrupt file or a codec this build cannot decode), MMVP skips it and plays another one. The controls card in the upper-left names the skipped file and the reason, and the same reason is written to `Data/F4SE/Plugins/MainMenuVideoPlayer.log`. A skipped video is not retried until the next time the main menu opens.

## Main-menu controls

| Key | Action |
| --- | --- |
| Tab | Play another random video |
| Backspace | Stop the video |
| Page Up | Increase video volume |
| Page Down | Decrease video volume (steps follow a perceptual curve, so each press sounds similar) |
| N | Play another dedicated soundtrack |
| M | Toggle dedicated/original video audio |

The hotkeys can be changed or disabled in `Data/F4SE/Plugins/MainMenuVideoPlayer.ini`.

Set `HelpMilliseconds=0` in that file to disable the upper-left filename and controls card completely.

## BK2 audio

Audio tracks embedded in a selected BK2 obey `MainMenuVolume` and the Page Up and Page Down volume controls. MMVP asks Bink for every selected file's actual track IDs and applies Fallout's main-menu source volume as a multiplier; silent BK2 files remain silent.

If a BK2 video has no built-in audio, place an XWM file beside it with the same name:

```text
AwesomeVideo.bk2
AwesomeVideo.xwm
```

A matching XWM is an explicit audio override. MMVP keeps the BK2 audio clock running but sets every embedded track to zero volume, then plays only the XWM soundtrack. This same-name sidecar behavior applies when no dedicated soundtrack is playing.

## Dedicated main-menu audio

Put audio-capable files in `Data/MainMenuAudio`; MMVP detects the library automatically. It accepts standalone audio such as MP3, FLAC, OGG, Opus, WAV, WMA, XMA, and XWM, plus video containers such as MP4, MKV, WebM, AVI, MOV, and BK2. It ignores the video stream and plays the first decodable audio stream.

An audio file whose basename matches the selected video is treated as its soundtrack and replaces embedded audio. If no same-name soundtrack exists, MMVP keeps decodable embedded audio; for a silent video it selects a random file from `MainMenuAudio` and avoids an immediate repeat. Press N for another random soundtrack. Press M to switch between dedicated and original video audio when both are available.

## Configuration and logs

Settings are in `Data/F4SE/Plugins/MainMenuVideoPlayer.ini`.

The log is written to `Data/F4SE/Plugins/MainMenuVideoPlayer.log`.

## Building from source

The GitHub Actions build is self-contained on `windows-2022`. The optional Linux-hosted cross-build in `scripts/build.sh` uses `Containerfile`, based on the public `highcanfly/llvm4msvc` 0.9.3 amd64 manifest pinned by digest. The container also checks out the pinned vcpkg revision and installs the FFmpeg build tools. Override `MMVP_BASE_IMAGE` when using an equivalent local image, and optionally choose a different output image with `MMVP_BUILDER_IMAGE`.

## Credits

Made with help from Codex.
