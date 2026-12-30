<h1 align="center">SampleCloud Beats</h1>

<p align="center">
  <b>The pads of <a href="https://sample.cloud/pads">sample.cloud/pads</a> as a free, open-source instrument plugin.</b><br>
  CLAP, VST3 and a standalone app for Windows and macOS, and an Audio Unit on macOS.
</p>

<p align="center">
  <a href="https://sample.cloud/beats"><b>Download</b></a> ·
  <a href="https://sample.cloud/pads">sample.cloud/pads</a> ·
  <a href="https://sample.cloud/docs/">API docs</a> ·
  <a href="https://github.com/agorka2000-droid/samplecloud-player">SampleCloud Player</a> ·
  <a href="https://github.com/agorka2000-droid/samplecloud-cpp">samplecloud-cpp</a>
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT license"></a>
  <img src="https://img.shields.io/badge/formats-CLAP%20%7C%20VST3%20%7C%20AU%20%7C%20standalone-informational.svg" alt="CLAP, VST3, AU, standalone">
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
  Each pad takes the colour of what it plays, as on the site: kick red, snare yellow, clap pink,
  hats blue, cymbals green, other percussion orange, bass violet, chords teal, melody lime.
  Alt-drag a pad onto another to move its sound (the two trade), Ctrl-drag (Cmd on a Mac) to copy
  it; a plain click only plays.
- **Per pad, like the site:** level, pan, tune, velocity sensitivity, attack / decay / sustain /
  release, start and end markers on the waveform (they move finer than the mouse, with a close-up
  of the marker while it moves; drag the middle to move the whole part), one shot, mono, gate and
  loop modes, eight choke groups.
- **Delay and reverb sends per pad:** the DELAY and REVERB knobs of a pad send it to them (after its
  envelope, pan and filter); the strip under the pads sets them up (time, feedback, tone; size,
  tone, pre-delay), and their MIX sends the whole kit as before. Saved like the filter.
- **A filter per pad:** a low cut (high-pass) and a high cut (low-pass), 12 dB/octave, as two
  points on a curve (FILTER, beside ENVELOPE): left-right sets where a point cuts, up-down its
  resonance; a double-click switches it off. Saved with the project and kit files; sample.cloud
  does not keep them in its kits yet.
- **Loops follow the tempo** of the host, or the kit's own tempo (drag it, scroll it, type it, or
  tap it). Three ways, as on the site: *Pitch* speeds the loop up like a record; *Slice* cuts it
  at its attacks and lays the slices on the new grid; *Stretch* time-stretches it (WSOLA). Slice and
  Stretch keep the pitch and are rendered in the background, so playing never waits.
- **The catalog in the plugin:** search, one-shots or loops, instrument, character and genre.
  Click a sound to hear its preview, double-click it or drag it onto a pad: it plays in full
  quality from the lossless web copy (FLAC, what the site's pads play), signed in or not. A sound
  already in the sample.cloud library on your computer (shared with SampleCloud Player and the
  command-line client) plays from there; the original is downloaded into it only when a sound has
  no web copy. While sounds load, the status line says how many are still to come and a pad shows
  how much has come; one that fails says why, with Retry. One sign-in serves both plugins.
  Right-click a sound to open its page on sample.cloud, copy the link, put it on the selected pad
  or (signed in) add it to your favorites.
- **Drag sounds into your DAW:** drag a sound from the browser out of the plugin's window onto a
  track in Ableton Live (or any program that takes files, or a folder) on Windows and macOS. It
  comes as a WAV (16-bit, 24-bit or 32-bit float) or AIFF (16 or 24-bit), set under **?**; a loop is
  stretched to the tempo of the plugin (the host's with Host), so it fits the project's bars as it
  is, or left as it is, with its tempo in the WAV's acid chunk. The files are kept in
  `Beats/Dragged` beside the sample.cloud library, where projects go on reading them.
- **Undo and redo:** the arrows by the tempo, or Ctrl+Z and Ctrl+Shift+Z / Ctrl+Y (Cmd on a Mac),
  undo and redo changes to the pads, the tempo and the master volume, up to 100 steps; a knob turned
  or a few quick clicks on a pad are one step, and each undo selects the pad it changed. The host's
  automation is not recorded; opening another kit starts a new history.
- **Sized for your screen:** the editor follows the host's scale, or on Windows the monitor's DPI
  when the host gives none (and again when the window moves to another monitor). On top of that,
  *Interface size* in the ? window (100 % to 200 %) makes everything bigger, the same in every
  instance; the window asks the host to grow with it.
- **Favorites, likes and dislikes, kept apart as on the site:** the heart saves a sound to your
  favorites (for you alone); the thumbs are your public like or dislike. Signed in, the browser
  shows *All sounds*, *No dislikes* (what you disliked is left out) or only your *Favorites* (the
  search words, type and facets still apply).
- **Generate sounds:** the browser's Generate tab makes sounds with sample.cloud's models (as on
  [sample.cloud/generate](https://sample.cloud/generate)): pick a model, describe any sound, and
  set what the model takes (length, key, bars, lyrics for the vocal model; the tempo is the
  plugin's). Ideas under the prompt fill it in for a bass note, an 808, a pad chord, a vocal hook, a
  sax lick or a drum loop ({note} in a prompt becomes the note picked beside it), and the model's own
  examples are a click away. Up to three takes at once. A finished sound goes onto a pad (button,
  double-click or drag) as your own unlisted sound on sample.cloud, so a saved kit keeps it; its
  page on sample.cloud puts it into your packs. Free with an account within a daily limit; it needs
  a confirmed email.
- **Voice:** the Voice model says a phrase you type (an MC shout, an ad-lib, a whispered hook) in a
  synthetic voice: pick the voice (the play button beside it lets you hear it), how it is said
  (whisper, spoken, shout) and the language, up to 200 characters. Ideas: MC shout, whisper. The
  fields come from the model's parameter list on sample.cloud, so new voices and options show up
  without an update of the plugin; "Use this prompt" on a made sound brings its voice back too.
- **Kit files:** drop a kit (`.json`) anywhere on the window to open it: one saved here, or a kit as the
  sample.cloud API gives it (`GET /v1/kits/{id}`).
- **Your own files:** drop WAV, AIFF, FLAC, MP3 or Ogg files onto a pad (several fill the pads after
  it), or load them from the pad's menu.
- **Kits on sample.cloud:** signed in, **Save** keeps the kit in your account (private, unlisted
  or public), **Save as new** makes a copy (a kit you already have of the same name: replace it or
  keep both), the Kits menu lists your kits and the public ones (your own ones and your kit files
  have a delete button, also on right-click), and **Share** copies the link of an unlisted or
  public kit. Pads with files from your computer can go
  along: after you confirm you made the sounds or may share them, they are uploaded with the kit
  and stay unlisted, playing only in kits that use them. Signed out (or with *Save as a file* in
  the Kits menu), kits are saved as files on this computer
  (`%LOCALAPPDATA%\sample.cloud\Beats\Kits` on Windows,
  `~/Library/Application Support/sample.cloud/Beats/Kits` on macOS). Kits use the site's own format, including
  the parts the plugin does not show (the sequencer pattern is kept as it is), so a kit opens the
  same on the site and in the plugin.
- **Effects:** one selectable effect per bank and one on the master (distortion, bit crusher /
  sample and hold, flanger; up to four knobs each, with a live picture of what it does), then a
  tempo-synced delay, a reverb and a compressor that turns into a limiter at the top of its ratio.
  Every effect setting is an automatable host parameter.
- Native CLAP, wrapped to VST3 with [clap-wrapper](https://github.com/free-audio/clap-wrapper);
  UI in [Dear ImGui](https://github.com/ocornut/imgui); no sample is ever loaded or freed on the
  audio thread.

There is no sequencer and no metronome: the DAW is the sequencer.

## Download and install

Get the newest build from [sample.cloud/beats](https://sample.cloud/beats) or [Releases](https://github.com/agorka2000-droid/samplecloud-beats/releases/latest):

| Platform | File | Installs |
|---|---|---|
| Windows 10/11 x64 | `SampleCloud-Beats-<version>-windows-x64-setup.exe` | CLAP, VST3 and the standalone app (or the same in a `.zip`) |
| macOS 10.15+, Apple Silicon and Intel | `SampleCloud-Beats-<version>-macos.pkg` | CLAP, VST3, AU and the standalone app |

The builds are not code-signed or notarized, so Windows SmartScreen and macOS Gatekeeper ask
before the first start; [docs/install.md](docs/install.md) shows how to open them, where every part
goes and how to uninstall.

The **standalone app** is the same instrument in a window of its own, played with the mouse, the
computer keyboard or a MIDI keyboard. Its audio and MIDI devices are in the window menu on Windows
(right-click the title bar) and in the app menu on macOS.

## Orangator, a synth for the pads (Windows)

The Windows release includes the [Orangator 3](https://sample.cloud/orangator) synthesizer (free, not
open source; Beats also works without it). Select a pad and click **Orangator** next to **Load file**
or right-click the pad and choose **Orangator**. The editor runs inside Beats. Preview, loop and
pause through the host, then use **Send to A01** (the target pad appears in the button) or **Back**
to discard the edits. Reopen the editor to change an assigned patch. Sending a sound is undoable.

The project and local kit file keep the patch and render settings. Beats writes a stereo float WAV
under %LOCALAPPDATA%\sample.cloud\Beats\Orangator. Set SCBEATS_ORANGATOR_DIR before launch to use
a different folder. Keep the WAV for exact playback without the DLL. If the file is missing, the
DLL can reconstruct the sample in memory. Sending to a pad is local. A cloud kit can use the rendered
file via the usual upload confirmation. Keep a local copy for further synth editing.

The Windows build detects the editor SDK at ../orangator3/include. After building Orangator,
add -DSCBEATS_ORANGATOR_RUNTIME=../orangator3/out/Orangator3 to the CMake configure command
from the Beats source folder to bundle the DLL, patches and integration test. Use an absolute
path for an installed SDK with -DSCBEATS_ORANGATOR_SDK=C:/path/to/Orangator3/sdk.
Set the SDK path to an empty string to disable the editor. For manual installation keep the
Orangator folder beside the .clap and .exe and inside the VST3 bundle next to its binary.

Release builds on GitHub take the Orangator that sample.cloud/orangator offers at that moment
(`packaging/windows/get-orangator.ps1`), so rebuilding Beats picks up a new Orangator by itself. A
local build copies whatever is in SCBEATS_ORANGATOR_RUNTIME each time it builds.

## Building

CMake 3.21+ with Visual Studio 2022 on Windows or Xcode's command-line tools on macOS; everything
else is fetched at configure time.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

The plugins and the app land in `build/plugins` (`SampleCloud Beats.clap`, `.vst3`, `.component`
on macOS, and the standalone `SampleCloud Beats.exe` / `.app`). `packaging/windows` (Inno Setup)
and `packaging/macos/package.sh` turn them into the installers; `.github/workflows/release.yml`
builds, tests and publishes both for a `v*` tag.

`scbeats_test_host` loads the built `.clap` like a DAW would: it puts test sounds on pads through
the plugin's state, plays notes offline and checks that pads play from CLAP and MIDI notes, that
loops fit the tempo with every sync mode and follow the host's tempo, that every effect changes the
sound, and that the state comes back; it writes a short `demo.wav`. With `--gui 10` it also opens
the editor.

`scbeats_cloud_check` (built, not a ctest) runs the plugin's kit code against sample.cloud with
the signed-in account (`--sign-in` signs in first): it saves a private test kit with an uploaded
test tone and a catalog sound, lists, opens and changes it, checks what a visitor sees, and
deletes it. The uploaded 0.3 s tone stays in the account.

On Linux the plugin builds and plays with the host's generic parameter view: the editor
(`src/editor_ui.cpp`) is portable, only its X11 window is still missing.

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
| `src/editor_ui.*` | the editor (Dear ImGui, the same on every platform) |
| `src/win32/`, `src/mac/` | its window: Win32 + Direct3D 11, NSView + Metal |
| `packaging/` | the Windows installer and the macOS package |
| `tools/scbeats_test_host.cpp` | the test host |

## License

MIT (`LICENSE`); the third-party code it is built from is listed in `THIRD_PARTY_NOTICES.md`. The
names and logos are not part of the license: see `TRADEMARKS.md`.
