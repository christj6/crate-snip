# CrateSnip roadmap

[CrateSnip](../README.md) / Roadmap · [Current controls](using-cratesnip.md) · [How to test](testing.md)

This page tracks known limitations, questions that need measurement, and ideas for future work. The order does not imply a release schedule. When a change ships, update the relevant guide and record how to verify it.

## Current limitations

### Waveform alignment in damaged MP3s

**What happens today.** When a file is truncated mid-frame, CrateSnip may be unable to build its MP3 frame index. Preview and export decode continuously, but the zoomed-in waveform can still land one encoded frame away from the audio.

**Workaround.** Listen to the cut before exporting. Use an intact source where possible.

**How to verify a fix.** Compare the zoomed-in attack, preview and exported samples at several positions in an unindexable file against a decode from the beginning. Include a cut before the damage and a cut that crosses it. Preserve successful exports of readable audio.

[MP3 reader](../src/Mp3Reader.cpp) · [Waveform alignment probe](../tests/WaveformAlignmentProbe.cpp) · [Damaged audio tests](../tests/DamagedAudioTests.cpp)

### Closing a window discards its regions

**What happens today.** The close prompt can prevent an accidental discard. Once the editor closes, the cut names and boundaries cannot be reopened as an editing session. Exported WAVs remain.

**Proposed change.** Save and reopen a set of cuts. Preserve names, order and exact frame boundaries, including overlapping cuts. Check whether the source still matches before restoring them. Test an unchanged source, a moved or missing file and a file replaced at the same path.

[Region model](../src/Region.h) · [Source identity](../src/SourceFile.h) · [Close handling](../src/EditorComponent.cpp)

## Performance issues

### Measure responsiveness when editing longer MP3 loops

The earlier seek-based path took 704–915 ms to attach a 4,097-frame loop 177 seconds into a three-minute MP3. Decoding and the first buffering now run on a worker, so attaching no longer waits for audio. The older measurement is a baseline to revisit.

1. Use the same long MP3 for all trials. Test a loop near the end at 4,096 and 4,097 frames.
2. Measure how long the worker takes to prepare each loop, and confirm that attaching it on the UI thread stays near zero.
3. Drag a boundary rapidly across the size threshold. Check that the UI stays responsive and the final drag determines the audible loop. Compare the result with a continuous decode.

[Preview setup](../src/PreviewPlayer.cpp#L55-L119) · [Preview worker](../src/PreviewLoader.cpp) · [MP3 boundary tests](testing.md#check-mp3-boundaries)

## Windows behavior to verify

These are open questions. Record the Windows version, device or network conditions, reproduction steps and observed result before classifying either as a bug.

### Does one-shot preview play the final samples on WASAPI?

Use a known cut with an impulse at its end. Record loopback output at several buffer sizes and compare the final impulse with the exported WAV. Check natural completion and manual **Stop preview** separately. The full tail should play on natural completion, and manual stop should release the device promptly for exclusive foobar2000 playback.

[Preview shutdown](../src/PreviewPlayer.cpp#L121-L165) · [Existing preview tests](../tests/RegionPreviewTests.cpp)

### Can a user switch away from an offline export share?

Save a network folder as the default, make the share unavailable and open a new editor. Try choosing a local folder while validation is pending, then again after it fails. Record how long the folder button stays disabled. Check whether a delayed result from the old share changes the new selection.

The desired behavior is to let the user choose a local destination promptly and keep that selection even if the old check finishes later. The [current editor test](../tests/EditorComponentTests.cpp) covers local folders and independent windows.

[Folder validation](../src/ExportController.cpp#L127-L196) · [Button states](../src/EditorComponent.cpp)

## Test coverage

The two cases below affect how `--probe-formats` judges output. A failed comparison alone does not establish that the editor produced the wrong audio.

### Compare MP3 cuts with a continuous reference

A 364,220-frame mono MP3 at 44.1 kHz and 192 kbps produced false failures for preview and export when the reference reader sought to frame 91,055.

- Read the reference continuously from frame zero through the cut.
- Verify that the correct output passes and a deliberate one-frame shift still fails.
- Until then, use the [MP3 boundary checks](testing.md#check-mp3-boundaries) to investigate timing.

[Reference read](../tests/AudioFormatProbe.cpp#L73-L84) · [Sequential read helper](../tests/SequentialCut.h)

### Check FLAC speaker layouts independently

For 6.1 and 7.1 FLAC, the default probe can compare a correct WAV with the source reader’s inferred speaker layout and report a failure.

- Use the independent layout from the focused surround tests as the reference.
- Check both the speaker mask and individual channel samples. Confirm that swapping two channels or changing the mask is detected.
- Until then, use `.\tests\Test-AudioFormats.ps1 -Surround61And71Only` with the [test prerequisites](testing.md#check-audio-formats).

[Layout comparison](../tests/AudioFormatProbe.cpp#L121-L124) · [FLAC export](../src/FlacExport.cpp)

## Enhancement ideas

| Idea | First useful outcome |
| --- | --- |
| Adjust boundaries from the keyboard | Nudge either edge by one sample frame. Undo a nudge or drag and keep loop playback aligned with the restored cut. |
| Use foobar2000 decoders for more formats | Open a local WavPack track through the player’s decoder. Verify the captured playhead, preview and exported frames. |
| Show the files actually saved | Extend the [export result](../src/ExportController.cpp#L264-L300) with final filenames, including collision suffixes, and **Reveal in Explorer**. |
| Import WAV and AIFF markers | Offer an optional action to turn consecutive embedded cue points into named cuts. Keep embedded labels when available. |
| Zoom to a selected region | Double-click a region to fit both edges with a small margin. Keep the [current single-click behavior](../src/WaveformView.cpp#L334-L347) for selecting without changing zoom. |
