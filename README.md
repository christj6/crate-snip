# CrateSnip

CrateSnip is a Windows companion app for foobar2000 that turns parts of tracks in your music library into WAV samples.

## Workflow

1. Right-click a track in foobar2000 and choose **Cut samples…**.
2. Zoom with the mouse wheel or the zoom buttons. Pan with the scrollbar or **Shift** + wheel. **Playhead** returns to the point captured from foobar2000.
3. Drag across the waveform to add a cut. Grab either edge of an existing cut on the waveform and drag it to move its start or end. When cuts overlap, use the **Regions** list to select the cut you want. Hold **Shift** while starting a drag on an edge to create a new cut there.
4. Click **Preview** to hear the selected cut once. Turn on **Loop preview** to repeat it while you adjust its edges. Use **Pause foobar2000** if the track is still playing in the player.
5. Edit the selected cut’s **WAV filename** or keep its numbered suggestion. The `.wav` suffix is fixed. Pasting a name strips control characters such as tabs and line breaks. Characters that Windows doesn't allow in filenames (`< > : " / \ | ? *`) are left out of the saved name. Others, such as `#` in `F#m`, are kept. Chunk numbers follow creation order.
6. Choose an **Export folder** and click **Export All**. Keep the editor open until it reports how many WAV files it exported. CrateSnip remembers the folder as the default for new windows. Each open window keeps its displayed folder until you choose another one there.

If some cuts fail because of a temporary problem, such as a disconnected drive, fix the problem and click **Retry failed cuts**. It uses the failed cuts’ original bounds, filenames, and export folder. To use a different name or folder, make the change and click **Export All**. Exporting to the same folder again can create numbered copies. If you choose **Cancel export and close**, any completed WAVs stay in the folder.

## First release

- Open local PCM WAV and AIFF, FLAC, MP3, Ogg Vorbis, Opus, WMA, and AAC files, including AAC audio in `.m4a` and `.mp4`. See the [tested audio formats](docs/audio-formats.md) for supported variants.
- Suggest lower camel case filenames such as `beatles-tomorrowNeverKnows-chunk1.wav`. A leading “The” is dropped from artist names. Symbols inside a word are dropped (`A$AP Rocky` becomes `aapRocky`), while separators such as `/` and `-` start a new word (`AC/DC` becomes `acDc`). If either tag is missing, the suggestion uses the source filename.
- Export 24-bit PCM WAVs at the source sample rate and channel count. Add a suffix when a filename is already taken.

## Implementation

CrateSnip is a standalone JUCE app with a small native foobar2000 launcher. The launcher reads the selected track and passes the playhead when that track is playing. Pause and Resume talk directly to the foobar2000 instance that opened the editor, including portable copies. Both controls require the native launcher. Preview and export share the same sample-frame boundaries. Keeping the audio reader separate from the editor leaves room to use foobar2000’s decoders later. [foobar2000 SDK](https://www.foobar2000.org/SDK) · [JUCE](https://juce.com/)

Preview uses the default stereo output. Tracks with more than two channels, such as 5.1, are mixed down for preview: the centre and surround speakers come in at -3 dB and LFE is left out. Exports keep every channel. Each track window keeps its own regions until it closes. CrateSnip asks before discarding markers or cancelling an active export when you close the window.

## Building

Needs Visual Studio 2022 or later (C++ desktop workload) and CMake 3.22+. From the repository root in PowerShell, initialize the JUCE submodule and build the app.

```powershell
git submodule update --init
.\build.cmd
```

`build.cmd` configures `build\` on first use and builds Debug and Release. The app is `build\CrateSnip_artefacts\Release\CrateSnip.exe`. If the foobar2000 component is installed, `build.cmd` also copies the new Release app over the component's copy, so foobar2000 runs it from the next **Cut samples…** without reinstalling. Close any CrateSnip windows first; the copy fails while one is open. Changes to the launcher itself (`launcher\`) still need the component rebuilt and reinstalled. Reinstall the component to update how Pause and Resume connect to foobar2000.

To build and run the tests from the repository root in PowerShell, run these commands in order.

```powershell
cmake -S . -B build -DCRATE_SNIP_BUILD_TESTS=ON
cmake --build build --config Release --target CrateSnipTests
.\build\CrateSnipTests_artefacts\Release\CrateSnipTests.exe
```

### Keeping the code small

Keep each class in one matching header and implementation pair. The app and test builds check a 500-line limit for each pair, including comments and blank lines. Standalone files and scripts each get the same limit. When a class grows, move a responsibility into its own class or module.

Run `cmake -P cmake/CheckSourceSize.cmake` from the repository root to check sizes without compiling. The check covers CrateSnip sources, tests, the launcher and build scripts. It excludes JUCE and build output.

## Building the foobar2000 launcher

Build the Release app, then download and extract the [foobar2000 SDK](https://www.foobar2000.org/SDK). Run the following command from the repo root in PowerShell.

```powershell
.\launcher\build.ps1 -SdkDirectory 'C:\path\to\extracted-sdk'
```

The script creates `build\foobar2000\foo_cratesnip.fb2k-component` with the x64 launcher and the Release app.

## Adding it to foobar2000

1. In 64-bit foobar2000 v2, open **Preferences → Components → Install…** and select `foo_cratesnip.fb2k-component`.
2. Apply the change and restart foobar2000.
3. Right-click one local track and choose **Cut samples…** from foobar2000’s context menu.

When the selected track is playing, the editor opens around an orange marker at the position captured when you invoked the command. Selecting a different track or opening a track while playback is stopped opens the full waveform.

If you previously set up CrateSnip through **Run service → Cut samples…**, use the new **Cut samples…** item in the main context menu. The old Run Services action launched CrateSnip with an empty playhead during playback.
