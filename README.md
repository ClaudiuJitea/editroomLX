<div align="center">

<img src="resources/icons/hicolor/editroom-128.png" width="96" alt="EditroomLX icon">

# EditroomLX

**A fast, native video editor for Linux.**<br>
Trim, grade, mix and export in 4K, or say what you want and watch it get cut.

[![Release](https://img.shields.io/github/v/release/ClaudiuJitea/editroomLX?label=release&color=4c8bf5)](https://github.com/ClaudiuJitea/editroomLX/releases/latest)
[![License: MIT](https://img.shields.io/badge/license-MIT-3da639)](LICENSE)
![Platform: Linux x86-64](https://img.shields.io/badge/platform-Linux%20x86--64-555)
![C++20](https://img.shields.io/badge/C%2B%2B-20-00599c)
![Qt 6](https://img.shields.io/badge/Qt-6-41cd52)
![Vulkan](https://img.shields.io/badge/GPU-Vulkan-ac162c)

[**Download**](https://github.com/ClaudiuJitea/editroomLX/releases/latest) ·
[What's new](#whats-new-in-17) ·
[Features](#features) ·
[Magic](#magic) ·
[Install](#install) ·
[Build](#build-from-source)

</div>

![The editor: media on the left, the viewer, the inspector and the timeline](docs/images/editor.png)

EditroomLX is the Linux port of [Editroom](https://github.com/robbietilton/Editroom), the open-source video editor for
the Mac. It's written from scratch in C++20 with Qt 6 and Vulkan, follows the Mac app feature by feature, and opens the
same `.room` projects.

- **Native and quick.** A 4K frame with three layers, a grade and a title is composed in about 15 ms on integrated
  Intel graphics. No proxies to make first.
- **Private.** Editing, captions, scene search and Local Magic all run on your computer. No account needed.
- **Open.** MIT-licensed, with no paid features.

## What's new in 1.7

EditroomLX 1.7 matches Editroom 1.7 for the Mac, and a full audit of the port fixed more than 30 bugs along the way.

- **Video scopes** beside the viewer: Waveform, RGB Parade and Vectorscope, in SDR and HDR
- **Playback speed** from 0.5× to 2×, with the pitch kept
- **Join Clips**, and Reverse for several clips or a whole group at once
- **A choice of recording** for files that have several, such as a camera and a microphone
- **Tabs you can drag** into the order you want
- **Exports that carry on** when a drive stops responding for a moment, and say so when a file can't be read
- **Frame-accurate** playback, cuts and exports, and a first launch that takes seconds instead of over a minute

**1.7.0.1** fixes a crash when a clip was dragged from Media to the timeline.

The release notes for [1.7](https://github.com/ClaudiuJitea/editroomLX/releases/tag/v1.7) have the rest.

![Video scopes: Waveform, RGB Parade and Vectorscope beside the picture](docs/images/scopes.png)

## Features

### Editing

- As many video and audio tracks as you need, with names, snapping, markers and in/out points
- Split, ripple trim, ripple delete, join, duplicate, freeze frame, reverse and detach audio
- Keyframed speed ramps, zooms and X/Y moves, with graphs you can drag
- Dissolves, dips and wipes, with edges you drag on the timeline
- Several projects open as tabs, with copy and paste between them
- Every change is one undo step, and work is recovered after a crash

### Colour and effects

- Looks, `.cube` LUTs, three grade wheels, exposure, contrast, temperature, tint and saturation
- Hue/Saturation, Levels, masks, green screen, drop shadow, blend modes and film grain
- HDR (HLG and PQ) and Apple Log, brought to Rec.709 or kept in HLG through to a 10-bit export
- Copy a grade, or all of a clip's properties, onto others

### Sound

- Waveforms, per-track meters, mute and solo, fades and gain lines
- Voice Isolation, a three-band equalizer with presets, and ducking under dialogue
- Loudness targets of −14, −16 and −23 LUFS, reached with a true-peak limiter

### Titles, captions and search

- Titles in any font, with outline, shadow, letter spacing and fades
- Captions made from what's said in your clips, with one shared look you place in the viewer
- Search your media by what's said in it, or by what it shows

### Export

- H.264 and HEVC through hardware encoders (VA-API, NVENC, Vulkan), with a software fallback
- Vertical, square and portrait shapes, with a window you drag to choose what stays in frame
- WAV, and FCPXML for Final Cut Pro
- A background queue, so you can keep editing

<table>
  <tr>
    <td width="50%"><img src="docs/images/effects.png" alt="A feathered mask with its handles in the viewer, Hue/Saturation and Levels"><br><sub><b>Effects.</b> A mask sized in the viewer, Hue/Saturation and Levels</sub></td>
    <td width="50%"><img src="docs/images/keyframes.png" alt="An X move with its graph in the inspector"><br><sub><b>Keyframes.</b> A pan across the frame, and its graph</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/images/sound.png" alt="Voice Isolation and the Equalizer on a clip's sound"><br><sub><b>Sound.</b> Voice Isolation and the Equalizer</sub></td>
    <td width="50%"><img src="docs/images/titles.png" alt="A title and its settings in the inspector"><br><sub><b>Titles.</b> Font, weight, size, outline and shadow</sub></td>
  </tr>
</table>

<p align="center"><img src="docs/images/export.png" width="620" alt="The export sheet, with a preview that plays"><br>
<sub><b>Export.</b> Format, shape, codec and loudness, with a preview that plays</sub></p>

## Magic

Ask for an edit in plain words, or leave the box empty for the best cut EditroomLX can make from your media. Point at
things with `@`: a clip, a marker, the selection or the playhead. Every Magic edit is one undo step.

| Who does the work | What it needs |
|:--|:--|
| **Local** | Nothing. It runs on your computer: cuts to the beat, changes length, pace and look, adds titles and captions, removes pauses, ramps speed |
| **Claude** | Claude Code, signed in to your plan |
| **ChatGPT** | Codex, signed in to your plan |
| **Gemini** | Google's Antigravity CLI, signed in |

<table>
  <tr>
    <td width="33%"><img src="docs/images/magic-box.png" alt="The Magic box with a request typed in"><br><sub><b>Ask</b> in your own words</sub></td>
    <td width="33%"><img src="docs/images/magic-thinking.png" alt="Magic sketching the cut on the timeline"><br><sub><b>It sketches</b> the cut on the timeline</sub></td>
    <td width="33%"><img src="docs/images/magic-cursors.png" alt="Magic's cursors making the edit"><br><sub><b>Cursors</b> make the edit in front of you</sub></td>
  </tr>
</table>

**Other AI apps** can edit an open project over [MCP](https://modelcontextprotocol.io), with 48 tools and a cursor of
their own on the timeline. The server listens on this computer only. Connect them in **Settings › Magic**.

## Install

Get the latest files from the [releases page](https://github.com/ClaudiuJitea/editroomLX/releases/latest).

**Ubuntu 26.04** (`.deb`)

```bash
sudo apt install ./editroom-lx_1.7.0.1_amd64.deb
```

**Other distributions with FFmpeg 8** (AppImage)

```bash
chmod +x Editroom-LX-x86_64.AppImage
./Editroom-LX-x86_64.AppImage
```

| | Needed |
|:--|:--|
| Processor | x86-64 with AVX2 (2015 and later) |
| Graphics | A Vulkan 1.1 driver. Without one, EditroomLX uses the processor |
| Libraries | FFmpeg 8 (`libavcodec62`), from your distribution |
| Desktop | Wayland or X11 |
| Hardware video on Intel | `intel-media-va-driver` (optional) |
| Scene search | `libonnxruntime1.23` (optional) |

The speech and scene models are about 150 MB each, and are downloaded only when you ask for them.

## Keyboard shortcuts

<details>
<summary>The ones you'll use most (all of them can be changed in <b>Settings › Shortcuts</b>)</summary>

| Playing and moving | | Editing | |
|:--|:--|:--|:--|
| Play or pause | `Space` | Split at the playhead | `Ctrl` `K` |
| One frame back, forward | `←` `→` | Ripple trim the start, end | `Q` `W` |
| Previous, next edit | `↑` `↓` | Ripple delete | `Shift` `Delete` |
| Loop | `L` | Select tool, Cut tool | `V` `C` |
| Full-screen viewer | `F` | Add a dissolve | `Ctrl` `D` |
| Set in, out | `I` `O` | Freeze frame | `Alt` `F` |
| Add a marker | `M` | Reverse | `Alt` `R` |
| Snapping, skimming | `S` `K` | Copy, paste properties | `Ctrl` `Alt` `C` `V` |
| Zoom to fit | `Shift` `Z` | Export | `Ctrl` `E` |

</details>

## Performance

Measured with `editroom-lx --bench` on an Intel i7-1265U laptop with Iris Xe graphics:

| | |
|:--|--:|
| Compose a 4K frame: three layers, a grade, a dissolve and a title | 15 ms |
| The same with Hue/Saturation, Levels, film grain and a blend mode | 32 ms |
| Decode 4K 10-bit HEVC (VA-API) | 260 fps |
| Decode 4K H.264 (VA-API) | 272 fps |
| Measure the loudness of an hour of sound | 1.8 s |

The GPU and the processor run the same compositor code, and their pictures differ by at most one code value.
[All the timings](docs/bench/BENCH-2026-12-27.md)

## Privacy

What you edit stays on your computer unless you choose Claude, ChatGPT or Gemini for a Magic edit, or connect another AI
app. There are no analytics. Update checks are off until you turn them on, and then run at most once a day.

## Build from source

On Ubuntu 26.04:

```bash
sudo apt install cmake ninja-build g++ qt6-base-dev glslang-tools libvulkan-dev \
  libavcodec62 libavformat62 libavutil60 libswscale9 libswresample6
git clone https://github.com/ClaudiuJitea/editroomLX.git && cd editroomLX
cmake --preset release && cmake --build --preset release
build/release/src/app/editroom-lx
```

It needs CMake 3.24, GCC 13 or Clang 17, Qt 6.8 and FFmpeg 8, or later.

<details>
<summary>Packages</summary>

```bash
cmake --build build/release --target package      # .deb and .tar.gz
scripts/make-appimage.sh "$PWD/build/tools"       # AppImage (the script says which tools it needs)
```

</details>

<details>
<summary>Tests</summary>

```bash
scripts/make-test-clips.py --set tests/media      # the clips some tests use
cmake --preset debug && cmake --build --preset debug && ctest --preset debug
QT_QPA_PLATFORM=wayland build/debug/tests/tst_present                          # drawing to a real window
build/release/src/app/editroom-lx --selftest tests/media /tmp/st               # the engine, without a window
build/release/src/app/editroom-lx --format-check /tmp/fc tests/media/*_h*.m*   # colour through every path
scripts/make-readme-shots.sh                                                   # the screenshots above
```

The speech and scene tests need `EDITROOM_WHISPER_MODEL` (a `ggml-base.bin`) and `EDITROOM_CLIP_MODEL` (a folder with
the quantised ONNX files and `tokenizer.json` of `Xenova/clip-vit-base-patch32`), and are skipped without them.
`EDITROOM_GPU=cpu` turns the GPU off.

</details>

## Documentation

| | |
|:--|:--|
| [docs/PARITY.md](docs/PARITY.md) | Every difference from the Mac app, and why |
| [docs/sync/](docs/sync/) | A record of each sync with the Mac app: what changed and what was fixed |
| [docs/bench/](docs/bench/) | Measured timings |
| [IMPLEMENTATION.md](IMPLEMENTATION.md) | How it's built |
| [PROMPT.md](PROMPT.md) | The goals and rules of the port |

Found a bug? [Open an issue](https://github.com/ClaudiuJitea/editroomLX/issues) with your distribution, graphics card
and the output of `editroom-lx --version`.

## Credits

EditroomLX is a port of [Editroom](https://github.com/robbietilton/Editroom) by
[@robbietilton](https://github.com/robbietilton) (Wonder Assembly LLC). Its design, its features, Magic and the `.room`
format come from the Mac app. Thank you for making it open source.

It's built with [Qt](https://www.qt.io), [FFmpeg](https://ffmpeg.org),
[whisper.cpp](https://github.com/ggml-org/whisper.cpp), [ONNX Runtime](https://onnxruntime.ai),
[miniaudio](https://miniaud.io), [Signalsmith Stretch](https://signalsmith-audio.co.uk/code/stretch/),
[RNNoise](https://github.com/xiph/rnnoise), [YuNet](https://github.com/opencv/opencv_zoo) and the
[Inter](https://rsms.me/inter/) typeface.

## License

[MIT](LICENSE). FFmpeg is linked dynamically under the LGPL, and the licences of bundled code are in `third_party/`.
