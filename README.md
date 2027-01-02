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
- **Loops without holding:** mode *Loop* plays *On / off* (a hit starts it, the next one stops it) or
  *While held*. The next loop of a choke group takes over; *Stop*, or a pad made a **Stop pad** in its right-click
  menu (for everything or for one group), ends them. In the standalone app *Stop* can also have a button of your
  controller: right-click it, or the settings under **Audio & MIDI**. On sample.cloud/pads such a loop plays while held.
- **Bars:** a sound of known tempo has faint lines at its bars on the waveform. With *Alt* held the markers keep to
  them, so one bar is cut out of four in two drags; the length in bars is beside the tempo, and the line on a playing
  pad has a segment for each. In *Live* a piece cut out of a loop plays once, unless the pad's mode is *Loop*.
- **One key:** the heading under the *Tune* knob has the key the pad sounds in, tuning included. A click on it is
  *Auto*: the pad is tuned to the kit's key, set beside the tempo, where *Tune all pads to it* does it for the whole kit
  but the drums. A loop that follows the tempo keeps its length. sample.cloud/pads does not know this yet.
- **Live: music from loops,** like clips in Ableton Live or on a Launchpad. Switch on *Live* above
  the pads and press a loop: it starts on the next bar, repeats, and stops on a bar when you press
  it again. While the host plays (and *Host* is on) the bars are the song's; otherwise the first loop
  starts at once and the others follow it. The step is the kit's (1/8 to 8 bars) or a pad's own;
  drum hits play at once unless their pad has a step. Loops are fitted to the tempo and repeat on the
  grid, so files that are not exactly a bar long stay together. Pads of one choke group take over
  from each other, like clips on one track. A waiting pad blinks and shows the beats left.
- **4 x 4 or 8 x 8:** one bank, or all four at once in the layout of a Launchpad's drum mode (A bottom
  left, B above it, C and D on the right). The computer's keys play the outlined bank.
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
  Kits from the site's Loop Mixer keep and play what it wrote for a loop: a shift in semitones and
  half or double time.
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
  comes as a WAV (16-bit, 24-bit or 32-bit float) or AIFF (16 or 24-bit), set in the
  settings (the gear); a loop is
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
- **AI assistants:** an MCP server, off until you switch it on, lets Claude Code, Codex and other
  MCP clients search the catalog, build and save kits, write the kit's pattern and render it: see
  [AI assistants (MCP)](#ai-assistants-mcp).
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

There is no sequencer and no metronome: the DAW is the sequencer. (The pattern a kit has for the
site's sequencer can be written and rendered by an AI assistant.)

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

### Lights on a controller's pads (standalone app)

With an **M-VAVE SMC-PAD** or an **Ableton Push** connected by USB, the pads show the colours of the kit's
sounds, loops in Live light up while they play, and every hit makes an effect: Flash, Rings, Cross, Sparks,
Rainbow or a flash in the sound's colour. Turn it on in the settings (the gear) under **Pad lights**; the MIDI
output and the controller are found by themselves or chosen there. **Test** plays the effect without a hit;
**Copy the report** gives the ports and what the controller answered as text, if it stays dark.

- SMC-PAD: if nothing lights, choose the preset that is active on it. Close MidiSuite. Colours go to the pad's
  working memory only, its saved settings stay as they are; it gets its own colours back when Beats closes.
- Push: close Ableton Live. The Push support follows its published protocol and was not tried on the hardware yet.

The SMC-PAD's protocol was worked out by [spectalive/smc-pad](https://github.com/spectalive/smc-pad) and
[fedepaj/open-smc-pad](https://github.com/fedepaj/open-smc-pad).

## Orangator, a synth for the pads (Windows)

The Windows release includes the [Orangator 3](https://sample.cloud/orangator) synthesizer (free, not
open source; Beats also works without it). Select a pad and click **Orangator** next to **Load file**
or right-click the pad and choose **Orangator**. The editor runs beside the pads (**Larger** gives it their place too, **Close without a sound** leaves the pad as it was). Preview, loop and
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

## AI assistants (MCP)

Beats can let an AI assistant on your computer work with the kit. It runs a
[Model Context Protocol](https://modelcontextprotocol.io) server (Streamable HTTP, JSON responses),
the same as [SampleCloud Chameleon](https://github.com/agorka2000-droid/samplecloud-chameleon)'s. The
assistant cannot listen, so Beats renders the pattern for it and describes the sound in numbers and
a spectrogram.

Turn it on in the settings (the gear at the right end of the top bar), on the page **AI assistants
(MCP)**: **MCP server**. The server listens on `127.0.0.1`
only (port 8768 by default; Chameleon has 8767), every request needs the bearer token, and requests
whose `Host` or `Origin` is not this computer are refused. **Copy the Claude Code command** puts this
on the clipboard:

```powershell
claude mcp add --transport http beats http://127.0.0.1:8768/mcp --header "Authorization: Bearer <token>"
```

**Copy the Codex config** copies a table for `%USERPROFILE%\.codex\config.toml` (`~/.codex/config.toml`
on a Mac):

```toml
[mcp_servers.beats]
url = "http://127.0.0.1:8768/mcp"
http_headers = { "Authorization" = "Bearer <token>" }
```

One server serves every Beats in the DAW; tools take an optional `instance` number (the default is
the only one, the one whose window is open, or the newest). The server is there while a Beats is
open. A second program with Beats in it (the standalone app beside the DAW, say) finds the port taken
and gets the server when the first one closes.

| Tool | What it does |
| --- | --- |
| `get_status` | instances, the kit each has open, unsaved changes, tempo, sounds still loading, the account |
| `get_kit` | the pads with their sounds and settings, and the pattern as text; `raw` gives sample.cloud's kit JSON |
| `list_kits`, `open_kit`, `new_kit` | your kits, public ones, kit files on this computer; open one by id, path or as JSON. An open kit with unsaved changes stays, unless `discard_changes` |
| `edit_kit`, `save_kit`, `delete_kit` | title, tempo, volume, visibility, Live; save on sample.cloud or as a file. A copy (`as_new`) is private unless `visibility` is given; the pads' own files are uploaded only with `upload_files` and `rights` |
| `search_sounds` | the search of the sample.cloud API (`GET /v1/assets`): words or a description (`mode: semantic`), type, instrument, genre, mood, attribute, tag and what to leave out, tempo, key, pack, `similar_to`, `goes_with`, `no_attribution`, sort, facets, pages |
| `list_search_terms`, `get_sound` | the terms the search takes; everything about one sound |
| `set_pads`, `move_pad` | sounds (catalog ids or files) and any settings on up to 64 pads at once, as one undo step; waits until they are loaded |
| `set_pattern` | the kit's step pattern, `{"A1": "x...\|x...\|x...\|x..o"}` or velocities, length and swing: the one [sample.cloud/pads](https://sample.cloud/pads) plays |
| `render_pattern` | the pattern (or one given in the call, up to 256 steps) through the pads and effects, offline: a WAV, each pad's level, an analysis and a spectrogram. `loop` makes a seamless loop, `solo` / `mute` / `effects` / `bpm` / `repeats` do what they say |
| `render_notes` | a list of notes, each with its own `start` and `length` (16ths, beats or seconds; fractions and overlaps are fine), rendered the same way: held basses, chords and melodies. A pattern holds every note for 0.9 of a step. The length counts for pads in mode gate or loop |
| `render_pad` | one hit of a pad, the same way |
| `read_render` | a render's audio in the answer; renders are also MCP resources `beats://renders/<id>.wav` (the newest 64) |
| `listen` | what a render sounds like to sample.cloud's sound model, and the most similar sounds (needs the sign-in) |
| `get_effects`, `set_effects` | the bank and master effects, delay, reverb, compressor |
| `play` | plays a render, a pad or a sound's preview to you |
| `undo` | undo and redo, the same history as the window's |

Renders are in `%LOCALAPPDATA%\sample.cloud\Beats\mcp\renders` on Windows and
`~/Library/Application Support/sample.cloud/Beats/mcp/renders` on macOS: WAVs (32-bit float; a loop has
its tempo in the acid chunk) to drag into the DAW. `SCBEATS_MCP_PORT` and `SCBEATS_MCP_TOKEN` (16
characters or more) in the environment start the server without touching the settings, and
`tools/mcp_client.py` calls the tools from a script.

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

`scbeats_mcp_test` calls the MCP server over HTTP as an assistant would, without sample.cloud.

`scbeats_live_test` plays pads on the grid and checks where each repeat falls, to 2 ms. The test
host's `--gui 10 --live` opens the editor with a Live kit that plays.

On Linux the plugin builds and plays with the host's generic parameter view: the editor
(`src/editor_ui.cpp`) is portable, only its X11 window is still missing.

## Inside

| File | What |
|---|---|
| `src/beats_plugin.*` | the CLAP plugin: ports, parameters, state, GUI, the kit model on the main thread |
| `src/engine.*` | voices and buses on the audio thread; programs published lock-free |
| `src/engine_live.cpp` | Live: pads that start, repeat and stop on the grid |
| `src/fx.*` | the effects |
| `src/stretch.*` | slice and WSOLA time stretching, ported from the site's `stretch.worker.ts` |
| `src/loop_render.*` | what a loop plays at the kit's tempo: sliced, stretched or transposed |
| `src/kit.*` | the site's kit format |
| `src/cloud_session.*` | sign-in, search, downloads, previews, kits (background threads) |
| `src/pattern.*`, `src/offline_render.*` | the site's step pattern; rendering it with an engine of its own |
| `src/pad_lights.*`, `src/midi_io.h` | lights on a controller's pads; the MIDI ports for them (WinMM, CoreMIDI) |
| `src/mcp/` | the MCP server, its tools, the sound analysis |
| `src/audio_file.*` | WAV, AIFF, FLAC, MP3 and Ogg decoding |
| `src/editor_ui.*` | the editor (Dear ImGui, the same on every platform) |
| `src/win32/`, `src/mac/` | its window: Win32 + Direct3D 11, NSView + Metal |
| `packaging/` | the Windows installer and the macOS package |
| `tools/scbeats_test_host.cpp` | the test host |

## License

MIT (`LICENSE`); the third-party code it is built from is listed in `THIRD_PARTY_NOTICES.md`. The
names and logos are not part of the license: see `TRADEMARKS.md`.
