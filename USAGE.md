# Using REverb

This is the manual. For what REverb is, how to install or build it, see the [README](README.md).

- [The scan](#the-scan)
  - [LV2 bundles](#lv2-bundles)
- [The plugin report](#the-plugin-report)
- [Framework type libraries](#framework-type-libraries)
- [Audio signal propagation](#audio-signal-propagation)
- [Debugging with reverb-minihost](#debugging-with-reverb-minihost)
  - [Breakpoints](#breakpoints)
  - [LV2 in the minihost](#lv2-in-the-minihost)
  - [The minihost menu](#the-minihost-menu)
  - [Commands](#commands)
  - [Playing input](#playing-input)
  - [The controller](#the-controller)
  - [Host identity](#host-identity)
  - [Crash reports](#crash-reports)
  - [Remote debugging](#remote-debugging)
  - [macOS: "library load disallowed by system policy"](#macos-library-load-disallowed-by-system-policy)
- [Development](#development)

## The scan

Open a plugin binary in IDA: the module itself, such as `Crush.vst3/Contents/MacOS/Crush`, `Fuzz.dll`, `Tremble.clap` or `Pump.lv2/Pump.dylib`. REverb detects its interfaces from the exported symbols as soon as the database opens. The full scan needs IDA's analysis, so it runs once the auto-analysis has finished. You can browse the file in the meantime. The plugin's log lines start with `[REverb]` in the Output window.

The scan labels the format-specific objects, identifies the framework (or lack thereof), loads its types, recovers the C++ classes, traces the audio signal and adds breakpoints. Its results are saved in the database, so reopening it doesn't scan again. *Edit > Plugins > REverb* triggers a full rescan.

### LV2 bundles

An LV2 binary says little about itself: its descriptors give URIs and functions only. Which plugins and UIs it holds, their ports, names and ranges are described in the bundle's Turtle file, `manifest.ttl` and the files it points to, in the `.lv2` folder next to the binary. REverb reads them before the scan. When there is no `manifest.ttl` next to the binary, it asks for one. Cancelling the selection goes on without it, and the ports stay unnamed.

## The plugin report

![The plugin report of a VST2 plugin](assets/screenshots/detection.png)

The *REverb plugin report* tab (also under *View > Open subviews*) sums up what the scan found:

- **Overview**: the plugin interfaces and the framework, with its version when it can be told,
- **The entry point** and **the format's structures**: 
  - VST2: the `AEffect` (unique ID, version, I/O, parameter and program counts, flags, and the function that builds it) and its callbacks,
  - VST3: the factory and its classes (beta),
  - CLAP: the entry, factory and descriptors,
  - LV2: the entry points (`lv2_descriptor`, `lv2_lib_descriptor`, `lv2ui_descriptor`), the bundle (its plugins, UIs and the Turtle files read), each descriptor and its callbacks, the extensions `extension_data` answers, the features `instantiate` looks for, the instance and the fields its ports are connected to,
- **The dispatcher** (VST2): the opcode switch, the plugin object and its vtable, the SDK class it derives from, the strings the plugin answers with (`effGetEffectName`, `effGetVendorString` etc.), its `canDo` answers, and the opcodes it handles,
- **Breakpoints**: the functions they were set on, by group (see [Breakpoints](#breakpoints)).

The functions found are renamed after their role (`vst2_dispatcher`, `vst2_processReplacing`, `clap_plugin__init`, `lv2_plugin__run`).

## Framework type libraries

![JUCE 7.0.12 types in the local types](assets/screenshots/types.png)

For a detected plugin, REverb loads the types of the matching format and framework version from IDA type libraries: the SDK types of VST2, VST3, CLAP and LV2, and the JUCE classes of the detected version, such as the `JuceVSTWrapper` above. They go into the local types, in a folder named after the framework and version, and the scan uses them to type the objects and functions it finds. Some data is also read from the generated `.inc` tables (such as `iids.inc` in VST3), which are built into the plugin.

The libraries are a separate download from the Releases page. Extract the archive into the `til` directory of your IDA user directory (`~/.idapro/til` or `%APPDATA%\Hex-Rays\IDA Pro\til`). The libraries land in `til/pc` or `til/arm`, where IDA looks for x86/x64 and ARM type libraries:

```sh
tar -xJf reverb-tils-<date>.tar.xz -C ~/.idapro/til
```

Without them REverb still works, and logs that they are not installed. The library is picked by the detected version: the newest one that is not newer than it. A JUCE newer than every library gets the newest one, with a warning.

The libraries ship uncompressed, about 2 GB, so that the archive compresses well. The first time one is used, REverb offers to compress them in place with IDA's own compression, which makes them about 8 times smaller without changing their contents:

- **Compress all of them now** compresses every installed library, in a wait box that shows the progress. It takes a few minutes. The choice is remembered: libraries extracted later, from a newer archive, are all compressed when the first of them is used. Cancel stops it without stopping the analysis, and it goes on from there next time.
- **Compress only this one** compresses the library being loaded, which takes a second or two. The question comes back for the next uncompressed one.
- **Don't compress** leaves them as they are, and is remembered.

Cancel in the question itself answers nothing; it is asked again next time.

### C++ class recovery

RTTI classes are matched with their vtables. Their methods, constructors and destructors are named, and virtual calls are resolved where the object's class is known. The plugin object gets its framework or SDK class, so calls through it decompile as method calls.

## Audio signal propagation

![The audio signal propagation graph](assets/screenshots/taint.png)

After the scan, REverb traces the audio buffers the host hands to the plugin through the functions they reach (for LV2, the buffers `connect_port` stores in the instance, read by `run`), following the virtual calls it resolves from RTTI. Each function reached gets a comment with its role and where its signal comes from (the `// REverb: DSP` lines at the top of the pseudocode above). Each resolved virtual call also gets a code xref, so IDA's xrefs and call graph see through it.

The results open in the *REverb audio signal propagation* tab next to the plugin report, also under *View > Open subviews*. The graph shows each function as a box, with its role (`read`, `pass`, `stash`, `none`) and the arguments that carry the signal, and arrows for direct and virtual calls. Right-click switches between the graph and a compact text tree.

## Debugging with reverb-minihost

![Debugging Dexed in the minihost, stopped in createEditor](assets/screenshots/dexed.png)

`reverb-minihost` is a minimal host that ships with the plugin, for every format REverb supports. REverb points IDA's debugger at it with the detection results, so pressing F9 loads the plugin and takes it through its lifecycle: entry point, instance creation, initialization, activation and processing. Its input starts silent: the `signal` and `note` commands play test signals and notes into it, and its main output plays on the default audio device (CoreAudio on macOS, WASAPI on Windows, ALSA on Linux).

The output starts at -12 dB and is clipped to full scale, so a broken plugin is heard without hurting. Samples that aren't numbers (NaN or infinity) are silenced, and the first block with them is logged. When the plugin stops at a breakpoint, the sound fades out, and it fades back in on Continue. Without a device, or with *Play audio* off, a clock paces the blocks instead.

Once processing runs, the plugin's own editor opens in a window of its own (Cocoa on macOS, Win32 on Windows, X11 on Linux). When the plugin allows it (VST3 `canResize`, CLAP `can_resize`, an LV2 UI without `ui:noUserResize`), the window can be resized by its edges, and the plugin may round the size. Turning its knobs reaches the plugin as a DAW would pass it on, and the log names every edit. For VST3, the messages between the component and the controller go through the minihost, which logs them with their attributes.

### Breakpoints

After the scan, REverb adds breakpoints on the functions of the detected format and framework, in groups under `/REverb/<name>` (`/REverb/VST3`, `/REverb/JUCE` in our example). The lifecycle ones start enabled, the per-block ones disabled. They are matched by what the scan found each function to be (`clap_plugin__init`, `vst2_dispatcher`, `lv2_plugin__instantiate`), so they also land in binaries whose symbols name those functions differently.

### LV2 in the minihost

The minihost reads the bundle's Turtle files next to the binary, as an LV2 host does, so the `.lv2` folder has to be complete (also on a remote target). A binary with several plugins takes `--class N` to pick one.

- **Parameters** are the plugin's control input ports, with the ranges and defaults of its Turtle. `save` stores their values, and the plugin's own state when it has `state:interface`, in a blob of the minihost's own.
- **Audio**: the main input and output are the ports of `pg:mainInput` and `pg:mainOutput`, or every audio port that isn't a sidechain. The sidechain is the ports marked `lv2:isSideChain` or in a group that is the `pg:sideChainOf` another. Other inputs stay silent.
- **Notes and the transport** go into the atom inputs that support `midi:MidiEvent` and `time:Position`.
- **The editor** is the plugin's UI binary, embedded in the minihost's window. Gtk and Qt UIs aren't embedded, and the log says which UI was skipped. Its knobs and messages reach the plugin, and the plugin's values and meters reach it.

### The minihost menu

![The minihost running Treble, with the controller and the REverb command line](assets/screenshots/minihost.png)

The minihost's log shows up in IDA's Output window. The *Debugger > REverb minihost* menu and its toolbar control it while it runs:

| Control | What it does |
|---------|--------------|
| Play / Pause | Runs blocks until paused, or stops running them |
| Run blocks... | Runs a number of blocks, then pauses |
| Next step | With "Step through phases" on, goes on to the next lifecycle phase, so you can set breakpoints between them |
| Info | Prints the plugin and engine state |
| Show plugin GUI | Opens the plugin's editor if closed |
| Mute audio | Mutes the audio output, or unmutes it |
| List parameters | Prints the plugin's parameters |
| Controller | Opens or closes [the controller](#the-controller) |
| Settings... | What the minihost is started with, in three tabs: General: the format, sample rate (0 for the audio device's), block size, whether the GUI opens and the audio plays, and a state to load. Host identity: who the host says it is (see [Host identity](#host-identity)). Remote target: the paths on the target and the channel port |

### Commands

While the minihost is connected, the Output window's command line has a "REverb" entry next to IDC and Python. Commands typed there go to the minihost, with IDA's history (Up/Down) and Tab completion of the command names and their keywords. While the plugin is stopped in the debugger, a typed command runs when it resumes. The same commands work on the minihost's standard input when it runs in a terminal (`reverb-minihost-<os> --help` lists its options). `help` lists them, and `help COMMAND` explains one.

| Command | What it does |
|---------|--------------|
| `info` | Basic info about the plugin being ran, the engine, the input and the audio output |
| `play`, `pause` | Run blocks until paused (ends step mode), or stop running them |
| `blocks N` | Run N blocks and pause |
| `next`, `run` | Go on to the next lifecycle phase, or end step mode |
| `params [PART OF A NAME]` | List the parameters, or those whose name has the text |
| `set <INDEX\|#ID\|NAME> <0..1>` | Set a parameter (normalized) |
| `save FILE`, `load FILE` | Save the plugin's state blob, or load one into it (on the target machine for a remote debugger) |
| `gui`, `gui close` | Open or close the plugin's editor |
| `mute [toggle]`, `unmute`, `volume [DB]` | The audio output, the volume is -90 to 0 dB |
| `signal`, `note`, `loop`, `endloop` | [Playing input](#playing-input) |
| `crash` | Make the plugin crash, to see a [crash report](#crash-reports) |
| `quit` | Unload the plugin and end the minihost |

### Playing input

Input commands play a clip once, and `loop` repeats it. Fields after a colon are optional:

- `signal [main|side] SPEC` plays on the main input or the sidechain:
  - VST2: channels 3 and up,
  - LV2: the sidechain ports,
  - All the others: every bus after the first.
  
  SPEC is one of:
  - `sine[:LEN_MS[:HZ[:DBFS]]]`, default `sine:1000:440:-12`
  - `impulse[:LEN_MS[:DBFS]]`, default `impulse:1000:0`
  - `noise[:LEN_MS[:DBFS]]`, default `noise:1000:-12`
  - `silence`, which stops at once
  - a WAV file, `FILE.wav[:GAIN_DB]` (gain -120 to +24 dB, default 0): 8 to 32-bit PCM or 32/64-bit float, mono or stereo, up to 600 s, played at the plugin's rate without resampling. The rest of the line is the path, quotes optional. With a remote debugger, it's a path on the target machine. Test samples (`pop`, `slide`, `major_octave`, `kick_808`) are in `assets/audio`, in the repository and next to the installed plugin.

  `signal` alone shows what plays.
- `note KEY[:LEN_MS[:VELOCITY]]` plays a note, held for half its length. KEY is 0 to 127 or a name, with C4 = 60 (`F#3`, `Bb2`, and `H3` for B3), the default is `C4:1000:0.8`. `note off` stops it.
- `loop N` plays the last signal or note N times in all, or until `endloop` for 0. `endloop` ends every loop after its current pass. For example, `note C4` then `loop 0` sends a note every second.

### The controller

The *Controller* (menu and toolbar) is a floating window with a piano, shown at the bottom right of the screenshot above. It's two octaves wide and shows more keys as the window grows, up to the 88 of a standard piano. A key plays while it's held, and dragging across keys plays each in turn. `<` and `>` move an octave.

- **Note** mode: the keys play notes at the velocity set above them (a held note plays for 30 s at most).
- **Signal** mode: the keys play the chosen waveform (sine, impulse or noise) at the key's frequency, on the main input or the sidechain, at the level set above them (a held key plays for 60 s at most)
- **Sample** mode: buttons play WAV files as they are, at the gain set above them, on the main input or the sidechain. A playing sample's button fills as it plays, and a click stops it. `+` (or dropping files on the buttons) adds samples, and a right-click removes one. The list is kept in IDA's settings, for every database. With a remote debugger, the files must be at the same paths on the target machine.

| Note | Signal | Sample |
|:---:|:---:|:---:|
| ![The controller in note mode, with a velocity knob](assets/screenshots/note.png) | ![The controller in signal mode, with a waveform selector and a level knob](assets/screenshots/signal.png) | ![The controller in sample mode, with a playing sample's button filling and a gain knob](assets/screenshots/sample.png) |

Its clicks are ordinary `note` and `signal` commands, so they mix with typed ones: whichever comes last plays.

### Host identity

The *Host identity* settings make the minihost pass for another host, as plugins often behave differently in each.

- **Name, vendor and version** are what the plugin asks the host for: the VST2 product and vendor strings and vendor version, VST3 `IHostApplication::getName`, and the `clap_host` fields.
- **Executable path**: frameworks such as JUCE don't ask, they read the host executable's path instead. For a path like `Ableton Live 11 Suite.app/Contents/MacOS/Live` or `REAPER.exe`, REverb links the minihost under that name in `reverb/hosts` in your IDA user directory (a hard link, or a copy on another drive) and starts it from there. With a remote debugger, the link has to be made on the target: the Output window shows the command.

The fields show the minihost's own values, which *Reset to defaults* puts back. The minihost logs the identity it shows when it differs from its own.

### Crash reports

When the minihost crashes outside a debugger, for example while fuzzing state blobs from a terminal, it logs a crash report: the cause, the thread, and the stack.

```
[minihost] crashed: SIGSEGV writing to 0x0 (not mapped), on the main thread
[minihost]   #0  0x100b09284 (_ZN3rvx4fuzz6fuzz_t13getEffectNameEPc+0x4)  Fuzz+0x3284  IDA 0x3284  <- the plugin
[minihost]   #1  0x100b17034 (_ZN12AudioEffectX10dispatcherEiixPvf+0xa4)  Fuzz+0x11034  IDA 0x11034  <- the plugin
[minihost]   #2  0x1009356a4 (_ZNK2rv4vst212_GLOBAL__N_18Vst2Host8dispatchEiilPvf+0x44)  reverb-minihost-macos+0x466a4  IDA 0x1000466a4
[minihost]       (10 more in the minihost)
```

Each frame shows its address, the nearest symbol when there is one close by, the module and offset, and the address in a database of that module loaded at its default base, ready for *Jump to address*. The plugin's frames are marked, and the minihost's own are folded. The process then ends with the original signal or exception, so scripts see the crash.

Under IDA's debugger, the debugger stops at the crash first, the report comes only if you pass the exception to the application.

`crash` tests it: it asks the plugin for a text through a null pointer (VST2 `effGetEffectName`, VST3 `getParamStringByValue`, CLAP `params.get_info`, LV2 `extension_data(NULL)`), so most plugins crash in their own code.

### Remote debugging

To debug a plugin on another machine, such as a Linux or Windows plugin from a Mac:

1. Run IDA's debug server there (`linux_server`, `win64_remote.exe` or `mac_server` from IDA's `dbgsrv` directory).
2. Copy over the plugin (for LV2, its whole `.lv2` folder) and the minihost for that OS: `reverb-minihost-linux`, `reverb-minihost.exe` or `reverb-minihost-macos`.
3. In IDA, select the remote debugger and set its host in *Debugger > Process options*.
4. Fill in the paths on the target in the minihost settings (*Remote target*).

On the target, the minihost listens on the channel port (23950 by default) and IDA connects to it, so the target's firewall has to let that port in.

The plugin's GUI opens on the target's screen. On Linux, the minihost needs an X server: start the debug server from a desktop session, or with `DISPLAY` set (`DISPLAY=:0 ./linux_server`). Without one, it logs that there is no display and carries on without the GUI.

The sound plays on the target's audio device too. On Linux, the minihost loads ALSA's `libasound.so.2` and plays on its `default` device, which goes through PipeWire or PulseAudio when one runs. Without the library or a device, it logs why and carries on, paced by the clock.

### macOS: "library load disallowed by system policy"

If the minihost can't load a plugin and dyld blames its code signature, it's macOS refusing it, not REverb:

- **Downloaded plugins** carry the quarantine attribute, and an ad-hoc signed one won't load with it. Remove it: `xattr -dr com.apple.quarantine <plugin folder>`
- **A binary taken out of its bundle** (a thinned slice, say) has a signature bound to the bundle's `Info.plist`, which no longer validates. Sign it ad hoc: `codesign --force -s - <binary>`

Keeping IDA's databases outside the bundle also keeps its signature intact.

## Development

### Batch analysis

`test/test.py` runs headless IDA over a set of plugin binaries in batch:

| Option            | Meaning                                                     |
|-------------------|-------------------------------------------------------------|
| `--idat PATH`     | `idat` executable to use (default `idat64`)                 |
| `-j N`            | parallel runs                                               |
| `--timeout SEC`   | per-sample limit (default 300)                              |
| `--work DIR`      | scratch directory for databases and logs                    |
| `--keep-logs DIR` | also save each sample's full IDA log                        |
| `--full-analysis` | wait for full auto-analysis before exiting (useful if one only needs to check the plugin format and the framework used) |

The name "test" is misleading: it doesn't check anything. I originally used it to bulk-check my plugin library. It needs a licensed IDA, so CI doesn't run it.

### Regenerating the id tables

`src/formats/vst3/iids.inc` and `src/formats/clap/exts.inc` are generated from the SDK headers (with regular expressions, nothing is compiled):

```sh
git clone --branch v3.8.1_build_84 https://github.com/steinbergmedia/vst3_pluginterfaces
python3 tools/incgen.py vst3 --sdk vst3_pluginterfaces --out src/formats/vst3/iids.inc

git clone https://github.com/free-audio/clap
python3 tools/incgen.py clap --sdk clap --out src/formats/clap/exts.inc
```

### Regenerating the type libraries

```sh
# Format & framework TILs, built in a Docker container
cd tools/tilgen

# Paths used by run.sh (these are the defaults)
export TILGEN_IDA=/opt/ida-pro          # a licensed IDA, run once by this user
export TILGEN_SDKS=~/Source/rv_sdks     # holds JUCE/ (git clone), vst3sdk/, clap/, VST_SDK_2.X/, lv2/ (git clone)
export TILGEN_XWIN=~/xwin/splat         # Windows SDK + CRT headers (`xwin splat`), for msvc ABIs
export TILGEN_IMAGE=reverb-tilgen       # the Docker image name

# One run per ABI (msvc64|msvc32|itanium64|itanium32|apple64|apple32|applearm64)
# (--source all|formats|juce). The apple ABIs also need a macOS SDK (--macsdk, or
# TILGEN_MACSDK with run.sh docker) and dummy databases made once on a Mac
# (build/dummy/)
# --raw stores the tils without IDA's zlib, so the final archive compresses better
./run.sh docker --abi itanium64 --source all --raw --force -j 4 --out ../../build/tils-final

# Pack the libraries into a release archive (optional)
./package.sh --input ../../build/tils-final --output ../../build/reverb-tils.tar.xz
```

`run.sh docker` builds the image from `tools/tilgen/Dockerfile` (GCC 12 and Debian 12 headers) on every run, only the first one takes a while. It mounts IDA, the SDKs and the xwin headers read-only and the repository read-write, so `--out` must be inside the repository. IDA's license is taken from `~/.idapro/ida.reg`, which is why IDA must have been started once by the same user. Pick `-j` for your machine: each job can use 1-2 GB of RAM.

Each til is parsed in its own process with `tools/tilgen/quarantine.c` preloaded. It delays `free()`, which works around a use-after-free in IDA 9.4's clang parser that otherwise crashes it on JUCE 7.0.6 and newer (and 7.0.3 on MSVC).

The VST2 type declarations are written by hand - please read the note in `tools/tilgen/vst2_types.h`. They are the base of the VST2 part of the type libraries.
