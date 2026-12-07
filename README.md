<h1 align="center">SampleCloud Beats</h1>

<p align="center">
  <b>The pads of <a href="https://sample.cloud/pads">sample.cloud/pads</a> as a free, open-source instrument plugin.</b><br>
  CLAP and VST3 for Windows; macOS and Linux build without an editor for now.
</p>

<p align="center">
  <a href="https://sample.cloud/pads">sample.cloud/pads</a> ·
  <a href="https://sample.cloud/docs/">API docs</a> ·
  <a href="https://github.com/agorka2000-droid/samplecloud-player">SampleCloud Player</a> ·
  <a href="https://github.com/agorka2000-droid/samplecloud-cpp">samplecloud-cpp</a>
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT license"></a>
  <img src="https://img.shields.io/badge/formats-CLAP%20%7C%20VST3-informational.svg" alt="CLAP, VST3">
</p>

<p align="center"><img src="docs/images/beats.png" width="900" alt="SampleCloud Beats: the 4x4 pads of bank A on the left, the selected pad's sound with its waveform, envelope and tempo sync in the middle, and the sample.cloud sound browser on the right"></p>

## What it is

[sample.cloud/pads](https://sample.cloud/pads) is a drum machine in the browser: 64 pads in four
banks, each playing a sound from the sample.cloud catalog, shaped with level, pan, tune, an
envelope, play modes and choke groups, saved and shared as kits. SampleCloud Beats is the same
instrument inside your DAW, with the same look and the same kits, so a kit built on the site opens
in the plugin and the other way round.

It is the second client of the sample.cloud [API](https://sample.cloud/docs/) after
[SampleCloud Player](https://github.com/agorka2000-droid/samplecloud-player), and like it an
MIT-licensed example for anyone who wants to put the catalog into their own sampler or groovebox.

## Features

- **64 pads in 4 banks** (A to D), played with the mouse (higher on a pad is louder), the computer
  keyboard (Z X C V / A S D F / Q W E R / 1 2 3 4) or MIDI notes. Bank A starts at note 36 (C2 in the
  plugin, C1 in some DAWs), the General MIDI kick; every pad's note can be set or learned from a MIDI keyboard.
- **Per pad, like the site:** level, pan, tune, velocity sensitivity, attack / decay / sustain /
  release, start and end markers on the waveform, one shot, mono, gate and loop modes, eight choke
  groups.
- **Loops follow the tempo** of the host, or the kit's own tempo (drag it, scroll it, type it, or
  tap it). Three ways, as on the site: *Pitch* speeds the loop up like a record; *Slice* cuts it
  at its attacks and lays the slices on the new grid; *Stretch* time-stretches it (WSOLA). Slice and
  Stretch keep the pitch and are rendered in the background, so playing never waits.
- **The catalog in the plugin:** search, one-shots or loops, instrument, character and genre.
  Click a sound to hear its preview, double-click it or drag it onto a pad. Signed in, sounds come
  in full quality into the sample.cloud library on your computer, shared with SampleCloud Player
  and the command-line client; one sign-in serves both plugins.
- **Your own files:** drop WAV, AIFF, FLAC, MP3 or Ogg files onto a pad (several fill the pads after
  it), or load them from the pad's menu.
- **Kits:** open public and unlisted kits of sample.cloud, and kit files; save kits; share a kit's
  link. Kits use the site's own format, including the parts the plugin does not show (the
  sequencer pattern is kept as it is).
- **Effects:** one selectable effect per bank and one on the master (distortion, bit crusher /
  sample and hold, flanger; up to four knobs each, with a live picture of what it does), then a
  tempo-synced delay, a reverb and a compressor that turns into a limiter at the top of its ratio.
  Every effect setting is an automatable host parameter.
- Native CLAP, wrapped to VST3 with [clap-wrapper](https://github.com/free-audio/clap-wrapper);
  UI in [Dear ImGui](https://github.com/ocornut/imgui); no sample is ever loaded or freed on the
  audio thread.

There is no sequencer and no metronome: the DAW is the sequencer.

## What the public API does not offer yet

The site's pads page uses a few internal routes that the public `/v1` API does not have. The plugin
works around them where it can and says so where it cannot:

| The site uses | Public API | In the plugin |
|---|---|---|
| `/_api/kits` (list, get, create, update, delete kits; session cookie) | no kit routes | Public and unlisted kits are read through the site's route without signing in. Your own kits cannot be listed or saved on sample.cloud: **Save** writes a kit file on this computer (`%LOCALAPPDATA%\sample.cloud\Beats\Kits` on Windows; the Kits menu has *Show folder*), and Share works for kits already on sample.cloud. [samplecloud-cpp](https://github.com/agorka2000-droid/samplecloud-cpp) already has `ListKits` / `GetKit` / `CreateKit` / `UpdateKit` / `DeleteKit` against `/v1/kits`, so this starts working the day that route exists. |
| `web_audio` (the FLAC web copy of a sound) in asset JSON | not in `/v1` assets | Signed in, a sound is added to your library and its original downloaded. Signed out, only sounds of opened kits play (the kit lists their web copies); catalog sounds play their previews in the browser. |
| `/_api/kits/uploads` (a user's own sounds in a kit) | none | Pads with files from your computer play and are saved in kit files; on sample.cloud they would be empty. |

## Building

Windows with Visual Studio 2022 (CMake 3.21+); everything else is fetched at configure time.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The plugins land in `build/plugins` (`SampleCloud Beats.clap`, `SampleCloud Beats.vst3`); copy them
to `C:\Program Files\Common Files\CLAP` and `...\VST3`.

`scbeats_test_host` loads the built `.clap` like a DAW would: it puts test sounds on pads through
the plugin's state, plays notes offline and checks that pads play from CLAP and MIDI notes, that
loops fit the tempo with every sync mode and follow the host's tempo, that every effect changes the
sound, and that the state comes back; it writes a short `demo.wav`. With `--gui 10` it also opens
the editor.

On macOS and Linux the plugin builds and plays, with the host's generic parameter view: the editor
(`src/editor_ui.cpp`) is portable, only its window (`src/win32/`) waits for a Cocoa and an X11
version, which SampleCloud Player already has.

## Inside

| File | What |
|---|---|
| `src/beats_plugin.*` | the CLAP plugin: ports, parameters, state, GUI, the kit model on the main thread |
| `src/engine.*` | voices and buses on the audio thread; programs published lock-free |
| `src/fx.*` | the effects |
| `src/stretch.*` | slice and WSOLA time stretching, ported from the site's `stretch.worker.ts` |
| `src/kit.*` | the site's kit format |
| `src/cloud_session.*` | sign-in, search, downloads, previews, kits (background threads) |
| `src/audio_file.*` | WAV, AIFF, FLAC, MP3 and Ogg decoding |
| `src/editor_ui.*` | the editor |
| `tools/scbeats_test_host.cpp` | the test host |

## License

MIT (`LICENSE`); the third-party code it is built from is listed in `THIRD_PARTY_NOTICES.md`. The
names and logos are not part of the license: see `TRADEMARKS.md`.
