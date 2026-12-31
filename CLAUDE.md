# SampleCloud Beats: rules for agents

- **Every update also updates the local build.** After a change to the plugin (a new version, and always
  before or together with a release), run on Windows in the main checkout:

  ```powershell
  pwsh tools/build-local.ps1
  ```

  The owner starts Beats from desktop shortcuts to the files in this checkout's `build/plugins` (CLAP, VST3,
  standalone), so those have to be the current version. The script rebuilds all three even while a host has
  Beats open, runs the tests and checks the version in each file. A build in another folder or worktree does
  not count: after merging, run it in the main checkout. If it says an open host still runs the old one, tell
  the owner to restart that host; do not close it.
- A new test executable also goes into both `--target` lists in `.github/workflows/release.yml`.
