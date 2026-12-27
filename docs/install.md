# Installing SampleCloud Beats

Beats comes as a plugin (CLAP and VST3 on Windows and macOS, and an Audio Unit on macOS) and as a
standalone app that runs without a DAW. Downloads are on the
[Releases](https://github.com/agorka2000-droid/samplecloud-beats/releases/latest) page.

Sounds from the sample.cloud catalog play without an account. Saving kits on sample.cloud and
downloading original files need a free account.

## Windows 10 / 11 (x64)

### With the installer

1. Download `SampleCloud-Beats-<version>-windows-x64-setup.exe` and run it.
2. The installer is not code-signed, so SmartScreen may show "Windows protected your PC". Click
   **More info**, then **Run anyway**.
3. Choose **Install for all users** (needs administrator rights) or **Install for me only**.
4. Pick what to install (all three by default):

   | Component | For all users | For you only |
   | --- | --- | --- |
   | CLAP plugin | `C:\Program Files\Common Files\CLAP\SampleCloud Beats.clap` | `%LOCALAPPDATA%\Programs\Common\CLAP\` |
   | VST3 plugin | `C:\Program Files\Common Files\VST3\SampleCloud Beats.vst3` | `%LOCALAPPDATA%\Programs\Common\VST3\` |
   | Standalone app | `C:\Program Files\SampleCloud Beats\` | `%LOCALAPPDATA%\Programs\SampleCloud Beats\` |

   Each comes with its own `Orangator` folder (the Orangator 3 synth for the pads); it has to stay
   beside the plugin or the app.

   The app gets a Start menu entry (and a desktop shortcut if you tick it).
5. Rescan plugins in your DAW.

To uninstall, use **Settings > Apps** (or **Control Panel > Programs and Features**), or the
"Uninstall SampleCloud Beats" entry in the Start menu. Your kits, downloaded sounds and sign-in
stay in `%LOCALAPPDATA%\sample.cloud`; delete that folder to remove them too.

Unattended installs: `setup.exe /VERYSILENT /SUPPRESSMSGBOXES` (for all users, from an elevated
prompt) or add `/CURRENTUSER` (for the current user only). `/COMPONENTS="clap,vst3"` leaves the app
out.

### From the zip

`SampleCloud-Beats-<version>-windows-x64.zip` has the same files. Copy the `.clap` file and the
`.vst3` folder to the folders in the table above, and `SampleCloud Beats.exe` anywhere you like. Copy
the `Orangator` folder beside the `.clap` and beside the `.exe`; the `.vst3` folder has its own.

## macOS 10.15 or later (Apple Silicon and Intel)

### With the installer package

1. Download `SampleCloud-Beats-<version>-macos.pkg`.
2. The package is not notarized by Apple (that needs a paid Apple Developer account), so a
   double-click says it "cannot be opened because Apple cannot check it for malicious software"
   (or "is from an unidentified developer"). Open it anyway, one of two ways:
   - **Control-click** (or right-click) the `.pkg` in Finder, choose **Open**, then **Open** in the
     dialog; or
   - double-click it once and close the warning, then open **System Settings > Privacy & Security**,
     scroll to the message about "SampleCloud-Beats-….pkg" and click **Open Anyway** (macOS 15
     asks for your password here).
3. Follow the installer. **Customize** picks the parts; all four are on by default:

   | Component | Installed to |
   | --- | --- |
   | CLAP plugin | `/Library/Audio/Plug-Ins/CLAP/SampleCloud Beats.clap` |
   | VST3 plugin | `/Library/Audio/Plug-Ins/VST3/SampleCloud Beats.vst3` |
   | Audio Unit (Logic Pro, GarageBand, …) | `/Library/Audio/Plug-Ins/Components/SampleCloud Beats.component` |
   | Standalone app | `/Applications/SampleCloud Beats.app` |

4. Rescan plugins in your DAW. Logic Pro checks new Audio Units at its next start; if Beats does
   not show up, run `killall -9 AudioComponentRegistrar` in Terminal and start Logic again.

The files the installer puts in place are not quarantined, so the plugins and the app open without
further prompts. The binaries are universal (arm64 and x86_64) and carry an ad-hoc signature,
which Apple Silicon requires to run any code.

### If macOS still blocks the app or a plugin

This happens only to copies that came another way than the installer (a zip, a copy from another
Mac). Remove the quarantine flag in Terminal, for the item you copied:

```sh
xattr -dr com.apple.quarantine "/Applications/SampleCloud Beats.app"
xattr -dr com.apple.quarantine "/Library/Audio/Plug-Ins/CLAP/SampleCloud Beats.clap"
```

To uninstall, delete the four items from the table above. Kits, downloaded sounds and sign-in are
in `~/Library/Application Support/sample.cloud`.

## The standalone app

The app is Beats in a window of its own: the same pads, sound browser, kits and effects as the
plugin, with your audio interface and MIDI keyboard instead of a DAW.

- **Audio and MIDI devices**: on Windows right-click the title bar (or press Alt+Space) and choose
  **Audio/MIDI Settings**; on macOS choose **SampleCloud Beats > Audio/MIDI Settings**. Pick the
  output device, sample rate, buffer size and the MIDI inputs to play from.
- Play the pads with the mouse, the computer keyboard (Z X C V / A S D F / Q W E R / 1 2 3 4) or
  MIDI notes. Without a DAW there is no host tempo: loops follow the kit's tempo (BPM box, or Tap).
- The same Windows menu, and the **File** menu on macOS, save and load the whole state (the kit and
  the effects) to a file, reset it, and turn **Restore Last Session** on or off.
