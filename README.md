<p align="center"><img src="resources/icons/hicolor/editroom-128.png" width="88" alt="EditroomLX icon"></p>

<h1 align="center">EditroomLX</h1>

<p align="center">A fast video editor for Linux, the port of Editroom for the Mac.<br>
C++20, Qt 6 and Vulkan. GPU where it helps, everything on your computer.</p>

<p align="center">
  <a href="https://github.com/ClaudiuJitea/editroomLX/releases">Download</a> ·
  <a href="#build">Build</a> ·
  <a href="docs/PARITY.md">Parity with the Mac</a>
</p>

![The editor: media, the viewer, the inspector and the timeline](docs/images/editor.png)

## Features

| | |
|:--|:--|
| **Timeline.** Trim, split, move with linked sound, Alt-copy, snapping, markers, in/out, fades, gain lines, dissolves and other transitions (drag their edges), keyframed speed ramps, zooms and X/Y moves. Name tracks. Skim clips in Media by hovering. Every change is one undo step. Several projects open as tabs, with copy and paste between them. | **Titles and captions.** Any font, size and colour, with outline, shadow, letter spacing and fades. Captions come from what's said in your clips, heard on this computer, with one shared look you place in the viewer. |
| **Colour.** Looks (Teal and orange, Film print, Mono…), exposure, contrast, saturation, three grade wheels with a brightness for each range, Hue/Saturation, Levels and .cube LUTs, and a switch to compare without the grade. Effects: masks, green screen, drop shadow, blend modes and film grain, copied between clips with Copy and Paste Properties. HDR (HLG, PQ) and Apple Log brought to Rec.709, or HDR projects kept in HLG and shown with an HDR screen's headroom. | **Sound.** Waveforms, per-track meters and solo, ducking under dialogue, Voice Isolation (the voice kept, the room and the noise turned down), an equalizer with presets, loudness targets (-14 / -16 / -23 LUFS) reached with a true-peak limiter, time-stretched speed changes. |
| **Fast.** One Vulkan compositor kernel (with an identical OpenMP CPU path): a 4K frame with three layers, a grade and a title in ~15 ms on Iris Xe, ~30 ms with Hue/Saturation, Levels, grain and a blend on top. Hardware decode (VA-API, Vulkan Video, NVDEC) with zero-copy DMA-BUFs: 4K 10-bit HEVC at ~265 fps. | **Export.** H.264 or HEVC through hardware encoders (VA-API, NVENC, Vulkan), 10-bit HEVC in HLG for HDR projects, FSR 1 EASU upscaling, libx264/libopenh264 fallback, WAV, FCPXML for Final Cut, vertical and square crops, and a background queue. |

<table>
  <tr>
    <td width="50%"><img src="docs/images/effects.png" alt="Effects: a mask with its handles in the viewer, Hue/Saturation and Levels"><br><sub>Effects: a mask (sized and moved in the viewer), Hue/Saturation, Levels</sub></td>
    <td width="50%"><img src="docs/images/keyframes.png" alt="An X move: a pan across the frame, with its graph"><br><sub>Keyframes: an X move and its graph</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/sound.png" alt="Voice Isolation and the Equalizer on a clip's sound"><br><sub>Voice Isolation and the Equalizer</sub></td>
    <td width="50%"><img src="docs/images/titles.png" alt="Titles, with outline, shadow and letter spacing"><br><sub>Titles: outline, shadow, letter spacing</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/export.png" alt="Export"><br><sub>Export: hardware H.264/HEVC, loudness targets, FCPXML</sub></td>
    <td width="50%"></td>
  </tr>
</table>

## Magic

Ask for an edit in plain words, or leave the box empty for the best cut EditroomLX can make from your Media. Point at
things with `@` (the playhead, the selection, a clip, a marker). It runs through Claude Code, Codex (ChatGPT), the Antigravity CLI (Gemini)
or **Local**, which needs no account and no network. Local Magic cuts to the beat, changes length, pace, look, music and
frame shape, adds titles and captions, cuts pauses out of talking and ramps speed. Other AI apps can edit over MCP
(45 tools on 127.0.0.1, plus a stdio bridge).

<table>
  <tr>
    <td width="33%"><img src="docs/images/magic-box.png" alt="The Magic box"><br><sub>Ask</sub></td>
    <td width="33%"><img src="docs/images/magic-thinking.png" alt="Magic scanning and sketching the cut"><br><sub>It scans and sketches the cut</sub></td>
    <td width="33%"><img src="docs/images/magic-cursors.png" alt="Magic's cursors making the edit"><br><sub>Cursors make it, one undo step</sub></td>
  </tr>
</table>

## On your computer, and the options

Speech (whisper.cpp) for captions and transcript search, scenes (CLIP) for finding "the dog" in Media, and faces
(YuNet) for the best moments. The speech and scene models are about 150 MB each and download only when you ask.
Nothing you edit leaves the machine unless you use Claude, ChatGPT or Gemini. Settings has five themes, editable shortcuts,
Magic's AI apps and opt-in update checks (at most once a day). Projects are `.room` files, shared with the Mac app.

<table>
  <tr>
    <td width="33%"><img src="docs/images/settings.png" alt="Settings › General"><br><sub>General: themes, saving, models</sub></td>
    <td width="33%"><img src="docs/images/settings-magic.png" alt="Settings › Magic"><br><sub>Magic and its AI apps</sub></td>
    <td width="33%"><img src="docs/images/settings-updates.png" alt="Settings › Updates"><br><sub>Updates</sub></td>
  </tr>
</table>

## Install

```bash
sudo apt install ./editroom-lx_*.deb        # from the releases, or build one below
```

For hardware video on Intel, install `intel-media-va-driver`. ONNX Runtime (`libonnxruntime1.23`) is only needed for
scene tags.

## Build

```bash
sudo apt install cmake ninja-build g++ qt6-base-dev glslang-tools libvulkan-dev \
  libavcodec62 libavformat62 libavutil60 libswscale9 libswresample6
cmake --preset release && cmake --build --preset release
build/release/src/app/editroom-lx                        # run it
cmake --build build/release --target package             # .deb and .tgz
scripts/make-appimage.sh "$PWD/build/tools"             # AppImage
```

Needs CMake 3.24+, GCC 13+ or Clang 17+, Qt 6.8+, OpenMP, the FFmpeg 8 shared libraries and a Vulkan 1.1 driver
(`EDITROOM_GPU=cpu` forces the CPU path).

<details>
<summary><b>Tests</b></summary>

```bash
cmake --preset debug && cmake --build --preset debug && ctest --preset debug
scripts/make-test-clips.py --set tests/media             # clips some tests use
build/release/src/app/editroom-lx --selftest tests/media /tmp/st              # headless engine check
build/release/src/app/editroom-lx --format-check /tmp/fc tests/media/*_h*.m*   # colour through every path
build/release/src/app/editroom-lx --bench bench-media    # timings
QT_QPA_PLATFORM=wayland build/debug/tests/tst_present    # GPU presenting (needs a display)
scripts/make-readme-shots.sh [rec-1.mp4 rec-2.mp4]       # the screenshots above
```

Speech and scene tests need `EDITROOM_WHISPER_MODEL=<ggml-base.bin>` and `EDITROOM_CLIP_MODEL=<folder with
Xenova/clip-vit-base-patch32's quantised ONNX files and tokenizer.json>`; without them they skip.
</details>

## More

[PROMPT.md](PROMPT.md) sets the goals, [IMPLEMENTATION.md](IMPLEMENTATION.md) the plan, and
[docs/PARITY.md](docs/PARITY.md) lists every difference from the Mac app. `docs/sync/` has one record per sync with
the Mac, and `docs/bench/` the measured timings.

EditroomLX is MIT-licensed. FFmpeg is linked dynamically (LGPL); the third-party licences are in `third_party/`.

## Credits

A port of [Editroom](https://github.com/robbietilton/Editroom), the open-source Mac video editor by
[@robbietilton](https://github.com/robbietilton) (Wonder Assembly LLC), MIT-licensed. Its design, features, Magic
and the `.room` format come from the Mac app. Thank you to the Editroom authors for making it open source.

Also built with [Qt](https://www.qt.io), [FFmpeg](https://ffmpeg.org), [whisper.cpp](https://github.com/ggml-org/whisper.cpp),
[ONNX Runtime](https://onnxruntime.ai), [miniaudio](https://miniaud.io),
[Signalsmith Stretch](https://signalsmith-audio.co.uk/code/stretch/), [RNNoise](https://github.com/xiph/rnnoise), [YuNet](https://github.com/opencv/opencv_zoo)
and the [Inter](https://rsms.me/inter/) typeface.
