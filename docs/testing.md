# Testing and benchmarks

[CrateSnip](../README.md) / Development · [Build guide](building.md) · [Format results](audio-formats.md#tested-inputs) · [Open test gaps](roadmap.md#test-coverage)

Run commands in PowerShell from the repository root. For a new checkout, [install the build tools and initialize JUCE](building.md#prepare-the-checkout). The tests build separately from the editor. Running `build.cmd` alone does not run them.

## Build and run the tests

```powershell
cmake -S . -B build -DCRATE_SNIP_BUILD_TESTS=ON
cmake --build build --config Release --target CrateSnipTests --parallel
.\build\CrateSnipTests_artefacts\Release\CrateSnipTests.exe
```

Stop if a build command fails so you do not test an old executable. A successful run prints `All CrateSnip tests passed` and exits with code 0. The suite covers launch arguments, naming, waveform editing, preview, export, damaged input, cache cleanup and editor interactions. No foobar2000 SDK, player or FFmpeg installation is required for this step.

GitHub runs the same Release build and tests on every pull request and every push to `main`, using the [Windows build workflow](../.github/workflows/windows-build.yml). It does not build the foobar2000 launcher or run the format, MP3 accuracy and manual checks below.

| What changed? | Add these checks |
| --- | --- |
| A decoder or file extension | [Format sweep](#check-audio-formats) and [individual file probe](#check-a-specific-file) |
| Channel mapping or WAV headers | [Focused surround checks](#check-audio-formats) |
| MP3 seeking, timing, loop edits or export | [MP3 accuracy](#check-mp3-boundaries) first, then [benchmarks](#measure-mp3-performance) |
| Player controls, audio output or packaging | [Manual check in foobar2000](#manual-check-in-foobar2000) |

## Check audio formats

The PowerShell scripts generate temporary test files with FFmpeg. The editor itself has no FFmpeg dependency. Check that PowerShell finds exactly one executable for each tool.

```powershell
Get-Command ffmpeg.exe, ffprobe.exe -CommandType Application | Select-Object Name, Source
```

If the error shows two executable paths joined together, look for both a package manager shim and a direct installation on `PATH`. Use a shell session with just one location for each command.

```powershell
.\tests\Test-AudioFormats.ps1 | Format-Table Format, Extension, Expected, Result -AutoSize
```

The default sweep checks all 37 [recorded inputs](audio-formats.md#tested-inputs). Success means **Result matches Expected** on every row, including unsupported combinations. A missing encoder, a failed fixture or even an unexpected success can fail the sweep. If support changed intentionally, update the expectations in [Test-AudioFormats.ps1](../tests/Test-AudioFormats.ps1) and the compatibility table together.

Use **one focused switch per run**. These checks exercise specific cuts, channel positions and metadata beyond the default sweep.

| Command | Coverage |
| --- | --- |
| `.\tests\Test-AudioFormats.ps1 -WmaCutsOnly` | Three WMA/ASF cuts crossing an attack, compared with continuous decoding |
| `.\tests\Test-AudioFormats.ps1 -VorbisSurroundOnly` | Three Vorbis layouts, 3.0, 5.0 and 5.1, including stereo preview |
| `.\tests\Test-AudioFormats.ps1 -Flac51LayoutsOnly` | Four FLAC cases, 5.0 and 5.1 with back or side speakers |
| `.\tests\Test-AudioFormats.ps1 -Surround61And71Only` | Nine 6.1/7.1 WAV, FLAC, Opus and Vorbis cases, including a FLAC with an explicit mask |
| `.\tests\Test-AudioFormats.ps1 -Mp3TimingOnly` | Ten MP3 cases covering low sample rates, gapless tags, missing or stale frame counts, late cuts and loops |

All three PowerShell scripts in `tests\` default to the Release build under `build\`. Use `-BuildDirectory` for another build root or `-Configuration Debug` for a Debug test executable.

## Check a specific file

Replace the example paths with local files. The format probe returns JSON. Inspect `status`, `decoder` and `details` for each file. The process can exit successfully even if one of the files failed.

```powershell
$tester = '.\build\CrateSnipTests_artefacts\Release\CrateSnipTests.exe'
& $tester --probe-formats 'C:\Music\sample.m4a'
```

**Before diagnosing a regression**, check the [known limitations of this probe](roadmap.md#test-coverage). A seek in the MP3 reference can shift the comparison. For 6.1 or 7.1 FLAC, an inferred reference layout can disagree with a correct export. Use the MP3 boundary checks or the independent surround checks to investigate.

### Compare the start of a sound

Use several encodings of the same source with a clear attack in the first channel.

```powershell
.\build\CrateSnipTests_artefacts\Release\CrateSnipTests.exe --probe-onsets 'reference.wav' 'encoded.mp3' 'encoded.m4a'
```

`onset` is the first decoded frame whose **first channel** exceeds 0.5 in absolute amplitude. A value of `-1` means the probe found no such frame. Compare frame numbers at equal sample rates, or divide each onset by its `rate` to compare seconds. This is a threshold test, so a change in level can move the crossing. For example, the same attack at frame 88,200 on two 44.1 kHz files starts at 2.000 seconds in both.

## Check MP3 boundaries

```powershell
.\tests\Test-Mp3PreviewAccuracy.ps1
.\tests\Test-Mp3PreviewAccuracy.ps1 -NearEnd
```

Each invocation tests nine combinations. It starts one sample before, exactly on and one sample after an encoded frame boundary. At each position it checks a 4,410-frame one-shot and loops of 4,096 and 4,097 frames. Preview and exported WAV samples are checked against a continuous decode.

The default generated case also checks a zoomed-in attack at three positions with a one-pixel tolerance. The near-end run and custom-file runs skip this visual check. To reproduce a specific late seek, use `-NearEnd -Mp3Path 'C:\Music\fixture.mp3'`. Choose a mono or stereo MPEG-1 Layer III file at 32–48 kHz with audible content around the test point.

## Measure MP3 performance

Keep the source file, computer and build configuration constant. Check sample accuracy before interpreting timing results.

### Batch export

```powershell
.\tests\Benchmark-Mp3Exports.ps1 -Iterations 3
```

By default the script generates a three-minute, 44.1 kHz stereo MP3 at 192 kbps. To compare two builds, pass the same `-Mp3Path` to both. The batch test accepts 1–20 iterations and needs at least six seconds of playable MP3 audio at 32–48 kHz.

The script times decoding, WAV writing and publishing. Each iteration covers ten cuts near the start, ten near the end and two far apart. It also runs one overlapping, out-of-order batch. Compare `Seconds` by batch and look for zero `MismatchedSamples`. In the three-iteration 44.1 kHz stereo run, 643,860 samples were checked against a continuous decode written at 24-bit precision.

### Short loops

Use a 44.1 kHz stereo MP3 with at least 93,512 playable frames. A four-second fixture is sufficient. The final argument is the number of iterations.

```powershell
.\build\CrateSnipTests_artefacts\Release\CrateSnipTests.exe --benchmark-mp3-loops 'C:\Music\fixture.mp3' 3
```

The probe starts at frame 93,000 and uses 512-frame transport blocks. `SetupMs` includes preparing, buffering and attaching the preview. `AttachMs` is just the attachment portion. Three iterations check 49,152 rendered samples. The probe also checks cancellation and whether rapid edits apply the latest bounds.

### Historical measurements

Use these figures for context. They came from earlier comparisons on the same fixtures within each run. They are machine-dependent and do not define pass thresholds.

The batch comparison used [`442c5f3`](https://github.com/christj6/crate-snip/commit/442c5f3de7c3e02f414ecf2a2c5c3c4d284820ac) as its baseline. That version of the benchmark checked 590,940 samples per build with no mismatches, before the far-apart pair was added.

| Batch | Before | After |
| --- | ---: | ---: |
| Ten 100 ms cuts near 1 second, median of 3 | 0.235 s | 0.101 s |
| Ten 100 ms cuts near 177 seconds, median of 3 | 8.993 s | 0.746 s |
| Seven overlapping, out-of-order cuts, one run | 3.250 s | 0.911 s |

On a separate ten-minute stereo MP3 at 44.1 kHz and 128 kbps, the median for ten late cuts fell from about 1.73 s to 0.11 s. The first late preview prepared in about 17 ms, including the index scan.

The short-loop comparison used [`79e34b3`](https://github.com/christj6/crate-snip/commit/79e34b3e3584b91243beaaf1dbea45efb20ef6d9) as its baseline. Each entry is the median of three runs.

| Loop size | Total setup before | Total setup after | Attachment before | Attachment after |
| ---: | ---: | ---: | ---: | ---: |
| 1 frame | 1,834.84 ms | 9.16 ms | 1,834.29 ms | 0.02 ms |
| 8 frames | 218.35 ms | 9.23 ms | 217.94 ms | 0.01 ms |
| 32 frames | 64.96 ms | 8.19 ms | 64.55 ms | 0.02 ms |
| 512 frames | 16.95 ms | 8.18 ms | 16.55 ms | 0.01 ms |

## Manual check in foobar2000

Automated probes render audio without testing the physical output device or the installed launcher. After an [installation or launcher update](building.md#build-the-component-package), use a local file you know well and an empty export folder.

1. Open the playing track with **Cut samples…**. Check the orange position marker. Open a different track and check that it shows the full waveform.
2. Pause and resume the originating player. Listen to a one-shot preview and a loop. Move an edge while looping and confirm that playback follows it.
3. Give two regions the same name and export. Verify two separate WAVs, both with the source rate and channel count. Export again and check that the previous files are intact.
4. Change the export folder in one window. Confirm that a new window picks up the change and the other open window keeps its original destination.
5. Close a window containing regions. Check that **Keep editing** preserves them and that discarding them leaves exported WAVs intact.

When reporting a failure, include the commit, build configuration, reproduction steps, expected and actual results, relevant error text or [log](using-cratesnip.md#troubleshooting) lines, and source properties. For playback problems, include the output device and mode. Remove private paths from shared logs.

## Where to make changes

| Area | Starting points |
| --- | --- |
| foobar2000 menu, track metadata and player controls | [Launcher](../launcher/Launcher.cpp), [launch arguments](../src/LaunchRequest.cpp), [playback commands](../src/FoobarRemote.cpp) |
| Region selection, boundaries and names | [Waveform](../src/WaveformView.cpp), [region list](../src/RegionPanel.cpp), [filename cleanup](../src/Region.cpp) |
| Opening tracks and aligning decoded frames | [Format rules](../src/AudioFormats.h), [reader selection](../src/RegionAudio.cpp), [MP3 tracks and cuts](../src/Mp3Track.cpp), [gapless timing](../src/Gapless.cpp), [PCM cache](../src/PcmCache.cpp), [its temporary file](../src/DecodedAudio.cpp) |
| Playback and looping | [Preview controls](../src/PreviewPlayer.cpp), [region audio source](../src/RegionPreview.cpp), [background loader](../src/PreviewLoader.cpp) |
| Folder selection, retries and file output | [Export controller](../src/ExportController.cpp), [WAV writing](../src/RegionExport.cpp), [temporary files and final names](../src/TemporaryExport.cpp) |

## Source-size rules

```powershell
cmake -P cmake/CheckSourceSize.cmake
```

The app and test builds run [this check](../cmake/CheckSourceSize.cmake) automatically. Keep a class in one matching header and implementation pair. C++ files in the same directory with the same base name share a **500-line limit**. For example, `WaveformView.h` and `WaveformView.cpp` count together, including blank lines and comments. Scripts are checked individually.

The check covers project code under `src`, `tests`, `launcher` and `cmake`, plus `CMakeLists.txt` and `build.cmd`. JUCE and generated build output are excluded. The check groups filenames and does not parse class definitions. If a pair grows too large, extract a separate responsibility and list its new files in [CMakeLists.txt](../CMakeLists.txt).
