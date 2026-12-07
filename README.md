*Want to experience the plugin without breaking any licenses? Check out the [reverb-examples](https://github.com/321Proteus/reverb-examples) repository!*

![REverb](assets/banner.svg)

> *"Music's the odyssey, [...] find the magic key"*
\- One-T + Cool-T, *The Magic Key*

REverb is a Work-In-Progress virtual instrument reverse engineering and debugging toolkit, available as an IDA Pro plugin.

Audio plugins are shared objects, mostly written in C and C++ (although Rust and C# plugins are also out there). Each format is heavily standardized to ensure uniform functionality across multiple hosts. The plugins also encode lots of useful metadata. REverb uses all of it: it finds the plugin's structures, names its functions, types them with the SDK and framework headers, follows the audio into the DSP code, and runs the plugin under IDA's debugger in a real host.

![The minihost with the controller and the REverb command line](assets/screenshots/minihost.png)

## Features

- **Plugin interface detection** from the exported symbols: VST2, VST3, CLAP and LV2
- **Object labeling**: entry points, factory objects, vtables, plugin descriptors, you name it, summed up in a [plugin report](USAGE.md#the-plugin-report)
- **[LV2 bundles](USAGE.md#lv2-bundles)**: the plugins, UIs and ports described in the bundle's Turtle files, read next to the binary and stored in the database
- **Plugin framework identification** from strings and RTTI signatures for JUCE, DPF and iPlug2
- **[Type declarations](USAGE.md#framework-type-libraries)** from the official SDKs (VST2, VST3, CLAP, LV2) and the JUCE plugin framework, per JUCE version
- **[Audio signal propagation](USAGE.md#audio-signal-propagation)**: follows the host's audio buffers from the process callbacks into the plugin's DSP code, through virtual calls, and shows the result as a tree or a graph
- **[C++ class recovery](USAGE.md#c-class-recovery)**: RTTI classes are matched with their vtables, their methods, constructors and destructors are named, and virtual calls are resolved
- **[Debugging host](USAGE.md#debugging-with-reverb-minihost)**: `reverb-minihost` is a real minimal multi-format host that runs plugins standalone or under IDA's debugger, locally or remotely, with:
  - the plugin's own DPI-aware and resizable GUI (for LV2, its UI binary embedded) and audio output,
  - breakpoints set on the interesting functions,
  - test signals, WAV files and notes as input, played from IDA's command line or a piano,
  - a customizable host name and executable path, for plugins that behave differently in each DAW,
  - crash reports that point straight into the IDB.

## Gallery

| | |
|---|---|
| ![Types of JUCE 7.0.12 in the local types](assets/screenshots/types.png) | ![The audio signal propagation graph](assets/screenshots/taint.png) |
| ![Debugging Dexed in the minihost](assets/screenshots/dexed.png) | ![The REverb plugin report next to the decompiled constructor of a VST2 plugin](assets/screenshots/detection.png) |

## Requirements

- IDA 9.2 or higher **with the Hex-Rays decompiler** for the database's architecture
- macOS, Windows or Linux; the minihost runs on each of them, and remotely on another one through IDA's debug servers

## Installation

1. Download `reverb-ida<version>.zip` for your IDA version from the [Releases](https://github.com/321Proteus/reverb/releases) page.
2. Install it with [hcli](https://hcli.docs.hex-rays.com/) (`hcli plugin install reverb-ida9.4.zip`), or unzip it into the `plugins` directory of your IDA user directory (`~/.idapro/plugins` or `%APPDATA%\Hex-Rays\IDA Pro\plugins`).
3. Download `reverb-tils-<date>.tar.xz` and extract it into the `til` directory of the same user directory, for the SDK and JUCE types:

   ```sh
   tar -xJf reverb-tils-<date>.tar.xz -C ~/.idapro/til
   ```

## Quick start

1. Open a plugin binary in IDA, for example `Crush.vst3/Contents/MacOS/Crush` or `Pump.lv2/Pump.dylib` from [reverb-examples](https://github.com/321Proteus/reverb-examples).
2. Wait for IDA's analysis to finish: REverb scans the plugin and opens the *REverb plugin report*.
3. Press F9. The debugger starts `reverb-minihost`, which loads the plugin.
4. Select "REverb" in the interpreter selector (next to IDC and Python at the bottom left), type `help` in the Output window's command line, or open the Controller from *Debugger > REverb minihost*.

A more in-depth manual for every view, command or setting can be found in [USAGE.md](USAGE.md)!

## Building from source

A few additional tools are required:
- IDA SDK for your preferred IDA version:
    - **SDK 9.4 and newer** ships its own CMake layout (`cmake/idasdk_init.cmake`), and REverb uses it.
    - **Older SDKs** need [`allthingsida/ida-cmake`](https://github.com/allthingsida/ida-cmake)
    cloned into the SDK root as `ida-cmake/`; REverb looks for `ida-cmake/bootstrap.cmake`.
- CMake 3.25 or higher
- A modern C++ compiler for your platform
- Recent Python and pip (for decl generation and tests)
- Docker (for TIL generation)
- Clang 21 or higher for clang-format

```sh
export IDASDK=/path/to/idasdk  # or pass -DIDASDK=... to CMake
cmake -B build -S . -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

On Windows, add `-A x64` to the configure step (Visual Studio generators).

The build goes to `$IDABIN/plugins/reverb/`, the folder an hcli install makes: `reverb.dll/so/dylib`, the minihost, the Qt module and `ida-plugin.json`, which IDA loads the folder by. Pass `-DIDABIN=$HOME/.idapro` or set the `IDABIN` environment variable to build straight into your user directory (without either it is `$IDASDK/bin`), or copy the folder to your plugins directory.

The controller is a Qt module, `reverb-qt.dylib/so/dll` next to the plugin, built against IDA's own Qt (a namespaced build). It only needs the Qt headers of the same minor version as IDA's (6.8 for IDA 9.4), for example from [aqtinstall](https://github.com/miurahr/aqtinstall): `aqt install-qt mac desktop 6.8.2 clang_64 --outputdir ~/Qt --archives qtbase`, then `-DQt6_DIR=$HOME/Qt/6.8.2/macos/lib/cmake/Qt6` at the configure step. Without them the module is skipped, and the plugin works without the controller.

`reverb-minihost` is built next to it, named for its OS (`reverb-minihost-linux`, `reverb-minihost-macos` or `reverb-minihost.exe`), so that the release can ship all of them in one directory. Pass `-DRV_BUILD_MINIHOST=OFF` to build the plugin alone.

The CI workflow in [`.github/workflows/build.yml`](.github/workflows/build.yml) is a complete, working example of the steps above for every platform. The batch analysis script and regenerating the id tables and type libraries are covered in [USAGE.md](USAGE.md#development).

## To Do

- Type declarations for other frameworks, like DPF and iPlug2: they don't have typical release cycles, just a steady stream of commits
- Live minihost input from an audio device (maybe)
- Following audio values through object fields, so taint survives buffers kept in heap objects or set outside the audio thread
- Tainting for parameters too, probably even simpler than the audio taints
  - When audio and parameter taints intersect, we have modulation
- More plugin formats, like AAX, AU and LADSPA/DSSI
- Scanning for typical DSP constants (sample rates, FFT tables, biquad coefficients)

## Contributing

Issues and pull requests are welcome. If you find a plugin binary that REverb mislabels or fails on, you can send the sample (or describe the problem) together with the `[REverb]` log output.

### On AI usage

The Python parts of the project (most of `tools/` and some parts of `test/test.py`) have been created strictly by "vibe-coding" - with a locally-running Qwen3.8-27B AI model working in agent mode. I also used Claude Opus and Sonnet 5.5 in some parts of the code, for example CLAP ID scanning and vtable reconstruction, but it was mostly chat-mode assistance. You can track the AI usage in the project through the pull request, in the "Note on AI usage" sections.

We encourage all potential contributors to use whatever code generation systems they find the most beneficial for the development of the plugin, as long as the ownership of the sources is clear and the code is maintainable, reviewable and "good".

## License

REverb is released under the [GNU General Public License v3.0](LICENSE).

The generated declaration files are derived from Steinberg's VST3 `pluginterfaces` and the CLAP headers, both MIT-licensed, and the type libraries also hold the LV2 headers, ISC-licensed. See their repositories for their notices.
Building requires the Hex-Rays IDA SDK, which is not included and is subject to its own license.
