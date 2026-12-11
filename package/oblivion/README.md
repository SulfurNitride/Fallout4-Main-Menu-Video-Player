# Main Menu Video Player for Oblivion

Development build. It needs in-game validation before a stable release.

## Installation

1. Install xOBSE (the Oblivion Script Extender) and the 32-bit Microsoft Visual C++ 2015-2022
   runtime if you do not already have it.
2. Apply a 4GB (Large Address Aware) patch to `Oblivion.exe`. The 4K menu movie and its video
   buffers need more memory than unpatched 32-bit Oblivion reliably has.
3. Install this archive with MO2/Vortex, or copy its contents into Oblivion's Data directory.
   The DLL belongs in `Data/OBSE/Plugins`. Let this mod win any conflict for
   `Video/Map loop.bik` and `Video/Oblivion iv logo.bik`.
4. Put ordinary videos in `Data/MainMenuVideos`. Subfolders are supported.
5. Launch through xOBSE. Only Oblivion 1.2.0416 is supported.

## How it works

Oblivion shows `Data/Video/Map loop.bik` behind the main menu, after the `Oblivion iv logo.bik`
intro. This plugin replaces those pictures with one of your videos, scaled to fit the movie's
frame (with black bars if its shape differs; `VideoFit=Fill` crops instead), and leaves everything else, including the menu and the music, to the
game. The package replaces both movies with short black 3840x2160, 60 fps carriers: the menu
takes its picture size from them, and the intro now lasts five seconds (skippable as before).
With no videos, or none playable, the black carrier shows.

Videos loop. Tab chooses another random video, Backspace pauses and resumes, Page Up/Down adjust
volume, N picks another soundtrack from `Data/MainMenuAudio` and M switches between it and the
video's own audio. A controls card shows in the top-left for a few seconds. The video's audio
replaces Oblivion's menu music, which is muted for the session and restored afterward (and
while the credits play); set `PlayVideoAudio=0` to keep the original music with a silent video.

Settings and logs are beside the DLL: `MainMenuVideoPlayer.ini` and `MainMenuVideoPlayer.log`.

The picture resolution is the menu movie's own (3840x2160 with the included carrier), not the
screen's; the game scales it to the screen. The video plays at its own frame rate. Decoding and
scaling run on the CPU.
