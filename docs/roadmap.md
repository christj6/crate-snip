# CrateSnip roadmap

## Bugs to fix

- **Keep MP3 previews aligned with exported WAVs.** A cut starting at frame 86,447 in a 44.1 kHz MP3 lands on an encoded frame boundary after priming. The transient arrives 1,152 samples later in the one-shot and 4,097-frame loop previews than in the continuous decode and exported WAV. Compare the one-shot preview, 4,096- and 4,097-frame loops, and WAV with a continuous decode at that start and one sample on either side. [Preview reader](../src/RegionAudio.cpp#L580)
- **Reject truncated AIFF exports.** A damaged 24-bit AIFF can publish a silent WAV when the requested region is beyond the remaining sound data. Test that this cut returns an error and publishes no WAV, and that the intact source exports the same cut correctly. [Region writer](../src/RegionAudio.cpp#L729)
- **Report the full duration of standard-rate VBR MP3s without a Xing header.** A nine-second 44.1 kHz fixture reported 66,816 frames when an independent decode produced 398,592. Compare the reported length with an independent decode of a tagless variable-bitrate MP3. [MP3 frame counting](../src/Gapless.cpp#L416)
- **Preserve 3.0 and 5.0 Vorbis speaker order.** Test both preview and WAV export with a distinct signal in each channel and compare the speaker order and samples with an independent decode. [Vorbis channel mapping](../src/RegionAudio.cpp#L495)
- **Preserve explicit 5.1 FLAC speaker masks.** A FLAC tagged with the side-speaker mask `0x060f` exported with a different mask. Verify the WAV mask and speaker samples for both the tagged side-speaker file and the standard layout. [FLAC layout handling](../src/RegionAudio.cpp#L694)

## Performance issues

- **Keep longer MP3 loop preparation off the editor thread.** At 177 seconds in a three-minute MP3, attaching a 4,097-frame loop blocked for 704–915 ms. Check responsiveness when dragging across the 4,096-frame boundary and confirm that playback follows the latest cut. [Preview setup](../src/EditorComponent.cpp#L478)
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
