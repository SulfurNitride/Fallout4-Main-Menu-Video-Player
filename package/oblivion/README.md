# Main Menu Video Player for Oblivion

Development build. It needs in-game validation before a stable release.

## Installation

1. Install xOBSE (the Oblivion Script Extender) and the 32-bit Microsoft Visual C++ 2015-2022
   runtime if you do not already have it.
2. Install this archive with MO2/Vortex, or copy its contents into Oblivion's Data directory.
   The DLL belongs in `Data/OBSE/Plugins`.
3. Put ordinary videos in `Data/MainMenuVideos`. Subfolders are supported.
4. Launch through xOBSE. Only Oblivion 1.2.0416 is supported.

## How it works

Oblivion shows `Data/Video/Map loop.bik` behind the main menu. This plugin replaces that
picture with one of your videos, scaled to fill the menu movie's frame (center-cropped), and
leaves everything else, including the menu, the intro movies and the music, to the game. With
no videos or an unplayable file the original movie plays.

Videos loop. Tab chooses another random video, Backspace pauses and resumes, Page Up/Down adjust
volume, N picks another soundtrack from `Data/MainMenuAudio` and M switches between it and the
video's own audio. A controls card shows in the top-left for a few seconds. The video's audio
replaces Oblivion's menu music (the plugin sets the engine's `fMainMenuMusicVolume` to 0 for the
session and restores it afterward); set `PlayVideoAudio=0` to keep the original music with a
silent video.

Settings and logs are beside the DLL: `MainMenuVideoPlayer.ini` and `MainMenuVideoPlayer.log`.

The picture resolution is the menu movie's own (2560x1440 with common HD replacements), not the
screen's. Decoding and scaling run on the CPU.
