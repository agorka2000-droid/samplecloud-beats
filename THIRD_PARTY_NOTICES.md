# Third-party code

SampleCloud Beats itself is MIT-licensed (`LICENSE`). It is built from the following projects;
binary releases must carry their license texts.

| Component | Where | License |
|---|---|---|
| [clap-wrapper](https://github.com/free-audio/clap-wrapper) | fetched by CMake | MIT |
| [CLAP SDK](https://github.com/free-audio/clap) | fetched by clap-wrapper | MIT |
| [VST 3 SDK](https://github.com/steinbergmedia/vst3sdk) 3.8 | fetched by clap-wrapper | MIT |
| [AudioUnitSDK](https://github.com/apple/AudioUnitSDK) (Audio Unit, macOS) | fetched by clap-wrapper | Apache 2.0 |
| [Windows Implementation Libraries](https://github.com/microsoft/wil) (standalone app, Windows) | fetched by clap-wrapper | MIT |
| [Dear ImGui](https://github.com/ocornut/imgui) | fetched by CMake | MIT |
| [samplecloud-cpp](https://github.com/agorka2000-droid/samplecloud-cpp) | fetched by CMake | MIT |
| [JSON for Modern C++](https://github.com/nlohmann/json) | fetched by samplecloud-cpp | MIT |
| [libcurl](https://curl.se/libcurl/) (macOS and Linux, system library) | linked by samplecloud-cpp | curl (MIT-style) |
| [dr_libs](https://github.com/mackron/dr_libs) (dr_wav, dr_flac, dr_mp3) | fetched by CMake | public domain or MIT-0 |
| [stb_vorbis, stb_image_write](https://github.com/nothings/stb) | fetched by CMake | public domain or MIT |
| [cpp-httplib](https://github.com/yhirose/cpp-httplib) 0.63.0 (the HTTP server of the MCP server) | fetched by CMake | MIT |
| Freeverb (algorithm and tuning, by Jezar at Dreampoint), written anew for the reverb | `src/fx.cpp` | public domain |
| [IBM Plex Sans Condensed](https://github.com/IBM/plex), built into the editor | `resources/fonts` | SIL Open Font License 1.1 (`resources/fonts/OFL.txt`) |

The Windows installer and zip also bundle [Orangator 3](https://sample.cloud/orangator)
(`Orangator/orangator.dll` and its patches), a separate program that Beats loads when it is there. It
is free but not open source, and the MIT license of this repository does not cover it. The license
texts of the code it is built from are in `licenses/Orangator`.

VST is a registered trademark of Steinberg Media Technologies GmbH.
