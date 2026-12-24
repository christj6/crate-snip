# CrateSnip

Turn part of a track in **foobar2000** into a WAV sample on Windows. Mark as many regions as you like, loop one while you adjust it, then export each region to a separate **24-bit PCM WAV**. CrateSnip leaves the source file untouched and keeps its sample rate and channel count.

[Install](#install-in-foobar2000) · [Make a cut](#make-your-first-cut) · [Build from source](docs/building.md) · [Find help](#find-help)

![CrateSnip with two blue regions on a stereo waveform. The orange line marks the captured playhead. The selected region, sustain.wav, spans 441 frames.](docs/images/editor.png)

*In this example, **Preview** plays `sustain.wav`, the brighter selection. **Export All** saves both `attack.wav` and `sustain.wav`. The player controls are dimmed because this editor was opened on its own.*

## Install in foobar2000

You need **64-bit foobar2000 v2 on Windows** and the file `foo_cratesnip.fb2k-component`. If you need to create the package, follow the [Windows build guide](docs/building.md).

1. In foobar2000, open **Preferences → Components → Install…**.
2. Select `foo_cratesnip.fb2k-component`, apply the change and restart foobar2000.
3. Right-click **one local track** and look for **Cut samples…** in the main context menu. Use this command even if an older **Run service** entry is still present.

**Updating an existing install?** `build.cmd` can refresh the installed editor. The component package is a separate file and can still contain an older editor. [Choose the right update procedure](docs/building.md#choose-what-to-update) before reinstalling.

## Make your first cut

1. **Open a track.** Try a PCM WAV or FLAC, or [check another format](docs/audio-formats.md#tested-inputs). While it plays in foobar2000, right-click that track and choose **Cut samples…**. The orange line marks the position captured when you opened it. You can also open a stopped track and start from the full waveform.
2. **Mark a region.** Drag across the waveform. Roll the mouse wheel to zoom around the pointer, then drag either edge to refine the cut.
3. **Listen.** Use **Pause foobar2000** if the player is still playing. Click **Preview** to hear the selection. Turn on **Loop preview** to hear changes as you move the edges.
4. **Name the WAV.** Select a row in **Regions** and edit **WAV filename**. CrateSnip supplies the `.wav` extension. Repeat for any other cuts.
5. **Save the files.** Click **Export folder…**, choose a destination, then click **Export All**. Wait for the result at the bottom of the window. If a file already exists, CrateSnip adds a number to the new filename.

**Export before closing.** Each window keeps its own region markers in memory. Closing discards them. If only some files were saved, [retry just the failed cuts](docs/using-cratesnip.md#recover-from-a-partial-export) before you close.

## Find help

| I want to… | Where to look |
| --- | --- |
| Select overlapping cuts, pan, or use shortcuts | [Waveform controls](docs/using-cratesnip.md#waveform-controls) |
| Fix missing playback controls or an export error | [Troubleshooting](docs/using-cratesnip.md#troubleshooting) |
| Check whether a file will open or how surround audio is handled | [Audio compatibility](docs/audio-formats.md) |
| Build the app, package it, or check which copy is installed | [Build and update guide](docs/building.md) |
| Run tests or investigate a timing mismatch | [Testing and benchmarks](docs/testing.md) |
| See known limitations and proposed changes | [Roadmap](docs/roadmap.md) |
