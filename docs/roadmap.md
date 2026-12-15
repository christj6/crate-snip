# CrateSnip roadmap

## Bugs to fix

- **Preserve 3.0 and 5.0 Vorbis speaker order.** `Test-AudioFormats.ps1 -VorbisSurroundOnly` compares preview and WAV export with an independent decode, and its 3.0 and 5.0 fixtures fail until this is fixed. [Vorbis channel mapping](../src/RegionAudio.cpp#L495)
- **Preserve explicit 5.1 FLAC speaker masks.** A FLAC tagged with the side-speaker mask `0x060f` exported with a different mask. `Test-AudioFormats.ps1 -Flac51LayoutsOnly` checks the WAV mask and speaker samples for the tagged side-speaker file and the standard layout, and fails until this is fixed. [FLAC layout handling](../src/RegionAudio.cpp#L694)

## Performance issues

- **Check responsiveness when editing longer MP3 loops.** The old seek-based path took 704–915 ms to attach a 4,097-frame loop at 177 seconds into a three-minute MP3. Decoding now runs on the preview worker. Transport attachment still waits for PCM read-ahead. Measure late-loop attachment and verify that playback follows the latest drag across the 4,096-frame boundary. [Preview setup](../src/EditorComponent.cpp#L510)
- **Reduce temporary storage for widely spaced MP3 cuts.** Two cuts an hour apart at 44.1 kHz stereo can require about 1.27 GB of temporary PCM because the exporter caches the span between them. Measure scratch usage for sparse cuts and verify that overlap and export order still match a continuous decode. [Batch cache range](../src/RegionAudio.cpp#L432)

## Test coverage

- **Use an independent speaker layout in the default FLAC format probe.** The default probe can flag correct 6.1 and 7.1 WAV exports by comparing them with the source reader’s inferred layout. Check these files against the independent layout used by the reference probe. [Format probe](../tests/AudioFormatProbe.cpp#L126)

## Current limitations

- **Closing the editor discards the cuts.** The close prompt protects against an accidental click, but there is no way to resume editing a track tomorrow. Let users save and reopen cut names and exact start and end frames. Check that the source audio still matches before restoring the cuts.

## Enhancement ideas

- **Make fine adjustments from the keyboard.** Let users nudge the selected cut’s start or end by one sample frame and undo a nudge or drag. Keep the loop preview aligned with the edited boundaries.
- **Open more of a foobar2000 library.** Try foobar2000’s decoders on a local WavPack track. Check that the editor opens at the captured playhead and that the preview and exported WAV contain the same selected frames.
- **Show the files actually saved.** List the final export filenames, including collision suffixes, and offer **Reveal in Explorer**. [Export summary](../src/EditorComponent.cpp#L640)
- **Import embedded WAV and AIFF markers as named cuts.** Offer an optional action to turn consecutive cue points into regions and use embedded labels when available.
- **Zoom to a selected region.** Double-click a region to fit both edges on screen with a small margin. [Current region reveal](../src/WaveformView.cpp#L394)
