`menu-smoke.mp4` is a synthetic FFmpeg test pattern, with no third-party media.
Regenerate with:

```sh
ffmpeg -f lavfi -i testsrc2=size=48x32:rate=12 -t 0.5 -c:v mpeg4 -q:v 4 -an -y menu-smoke.mp4
```
