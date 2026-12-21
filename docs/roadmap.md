# CrateSnip roadmap

## Performance issues

- **Re-measure MP3 preview and export on Windows.** Indexed MP3s now read each cut directly instead of decoding from the start of the file. On Linux, a 30-second cut 59 minutes into an hour-long 320 kbps MP3 took about 50 ms to decode, compared with 5.7 s from the start. Rerun the batch export and loop benchmarks and update their tables. [Exact MP3 reads](../src/Mp3FrameReader.cpp)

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
