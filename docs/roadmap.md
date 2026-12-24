# CrateSnip roadmap

## Performance issues

- **Check responsiveness when editing longer MP3 loops.** The old seek-based path took 704–915 ms to attach a 4,097-frame loop at 177 seconds into a three-minute MP3. Decoding now runs on the preview worker. Transport attachment still waits for PCM read-ahead. Measure late-loop attachment and verify that playback follows the latest drag across the 4,096-frame boundary. [Preview setup](../src/PreviewPlayer.cpp#L54-L118)

## Windows behavior to verify

These cases need testing on Windows before treating them as confirmed bugs.

- **Check the end of one-shot previews on WASAPI.** At several buffer sizes, use loopback to record a short cut ending in an impulse. Check whether releasing the device at natural completion drops the last samples. Verify that manual Stop still releases the device promptly for foobar2000’s exclusive output. [Preview shutdown](../src/PreviewPlayer.cpp#L120-L164)
- **Check folder selection with an offline network share.** Launch with an unavailable share saved as the export folder. Try choosing a local folder while validation is pending and again after it fails. The chooser should open without waiting on the old share, and a late result should leave the new selection intact. [Folder validation](../src/ExportController.cpp#L127-L196)

## Test coverage

- **Use a continuous MP3 reference in the default format probe.** With a 364,220-frame mono MP3 at 44.1 kHz and 192 kbps, `--probe-formats` sought to frame 91,055 and incorrectly flagged both preview and export. Decode from the beginning for the reference. Verify the correct output passes and a deliberate one-frame shift still fails. [Reference read](../tests/AudioFormatProbe.cpp#L96-L107)
- **Use an independent speaker layout in the default FLAC format probe.** The default probe can flag correct 6.1 and 7.1 WAV exports by comparing them with the source reader’s inferred layout. Check these files against the independent layout used by the reference probe. [Format probe](../tests/AudioFormatProbe.cpp#L144-L147)

## Current limitations

- **The zoomed-in waveform can still be a frame off in damaged MP3s.** Files that can't be indexed, such as one truncated mid-frame, still use JUCE's seek for the waveform. Preview and export decode them continuously and stay aligned.
- **Closing the editor discards the cuts.** The close prompt protects against an accidental click, but there is no way to resume editing a track tomorrow. Let users save and reopen cut names and exact start and end frames. Check that the source audio still matches before restoring the cuts.

## Enhancement ideas

- **Make fine adjustments from the keyboard.** Let users nudge the selected cut’s start or end by one sample frame and undo a nudge or drag. Keep the loop preview aligned with the edited boundaries.
- **Open more of a foobar2000 library.** Try foobar2000’s decoders on a local WavPack track. Check that the editor opens at the captured playhead and that the preview and exported WAV contain the same selected frames.
- **Show the files actually saved.** List the final export filenames, including collision suffixes, and offer **Reveal in Explorer**. [Export summary](../src/ExportController.cpp#L264-L300)
- **Import embedded WAV and AIFF markers as named cuts.** Offer an optional action to turn consecutive cue points into regions and use embedded labels when available.
- **Zoom to a selected region.** Double-click a region to fit both edges on screen with a small margin. [Current region reveal](../src/WaveformView.cpp#L386)
