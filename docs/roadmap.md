# CrateSnip roadmap

## Audio and export bugs

### High priority

- **Align the zoomed MP3 waveform with preview and export.** Fully load the [four-second test track](../tests/Test-Mp3PreviewAccuracy.ps1#L30), then draw 800 pixels at 16 frames per pixel. With the view starting at frames 86,446, 86,447 and 86,448, the attack at frame 88,200 appears 26–52 ms late. Keep it within one pixel of the exported WAV at all three positions. [Waveform reader](../src/WaveformView.cpp#L61)
- **Handle missing or invalid Xing frame counts.** A four-second VBR MP3 with the optional count omitted produced a timeline of over a trillion frames. Test both an absent count field with its flag cleared and a present count of zero. Fall back to counting complete audio frames, skip the metadata packet and verify duration and late cuts against a continuous decode. [Frame scanner](../src/Gapless.cpp#L503-L515)

### Other confirmed bugs

- **Preserve 6.1 Opus speaker order.** Export a mapping family 1 file with a distinct tone per channel. The WAV currently uses `0x13f`. Verify mask `0x70f` and compare every channel with an independent decode, especially back center, side left and side right. [Opus mapping](../src/RegionAudio.cpp#L772-L779)
- **Preserve explicit 5.0 FLAC side speakers.** A FLAC tagged `WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x607` exports as `0x037`, moving the side pair to the rear. Honor compatible masks below six channels and keep the default layout for untagged files. Check the WAV mask and samples against an independent decode. [FLAC layout](../src/FlacExport.cpp#L36-L49) · [WAV export](../src/RegionAudio.cpp#L989-L1000)
- **Save valid MP3 cuts when another cut is unreadable.** Truncate a three-minute tagged MP3 to half its byte length. Export 100 ms at one second, then repeat with a second cut at 177 seconds. Both cuts currently fail together. The early WAV should match its solo export and only the late cut should fail. Preserve cancellation and source-change checks. [Batch export](../src/RegionAudio.cpp#L1095-L1110)

## Performance issues

- **Keep fast MP3 seeking for widely separated cuts.** Export two 100 ms cuts from a three-minute, 44.1 kHz stereo MP3 at 128 kbps. Keep the second at 177 seconds. Starting the first at frame 6,000 took 787 ms versus 29 ms at 4,410 and 23 ms at 11,025. Limit any forward decode to the early cut, retain indexed seeking for the late cut and compare both WAVs with a continuous decode. [Seek setup](../src/Gapless.cpp#L669-L713) · [Fallback](../src/WindowsAudio.cpp#L597-L620)
- **Reuse the MP3 frame count for early previews.** On a 30-minute MP3 without Xing or Info, preparing a 100 ms preview took 25.7 ms at one second and 3.3 ms at 1,790 seconds after warm-up. Alternate those starts and verify that repeated early previews avoid rescanning the file. Invalidate the cached count when the source changes. [Index selection](../src/RegionAudio.cpp#L699-L706)
- **Check responsiveness when editing longer MP3 loops.** The old seek-based path took 704–915 ms to attach a 4,097-frame loop at 177 seconds into a three-minute MP3. Decoding now runs on the preview worker. Transport attachment still waits for PCM read-ahead. Measure late-loop attachment and verify that playback follows the latest drag across the 4,096-frame boundary. [Preview setup](../src/EditorComponent.cpp#L510)

## Windows behavior to verify

These cases need testing on Windows before treating them as confirmed bugs.

- **Check the end of one-shot previews on WASAPI.** At several buffer sizes, use loopback to record a short cut ending in an impulse. Check whether releasing the device at natural completion drops the last samples. Verify that manual Stop still releases the device promptly for foobar2000’s exclusive output. [Preview shutdown](../src/EditorComponent.cpp#L590-L617)
- **Check folder selection with an offline network share.** Launch with an unavailable share saved as the export folder. Try choosing a local folder while validation is pending and again after it fails. The chooser should open without waiting on the old share, and a late result should leave the new selection intact. [Folder validation](../src/EditorComponent.cpp#L670-L739)

## Test coverage

- **Use a continuous MP3 reference in the default format probe.** With a 364,220-frame mono MP3 at 44.1 kHz and 192 kbps, `--probe-formats` sought to frame 91,055 and incorrectly flagged both preview and export. Decode from the beginning for the reference. Verify the correct output passes and a deliberate one-frame shift still fails. [Reference read](../tests/AudioFormatProbe.cpp#L92-L103)
- **Use an independent speaker layout in the default FLAC format probe.** The default probe can flag correct 6.1 and 7.1 WAV exports by comparing them with the source reader’s inferred layout. Check these files against the independent layout used by the reference probe. [Format probe](../tests/AudioFormatProbe.cpp#L126)

## Current limitations

- **Closing the editor discards the cuts.** The close prompt protects against an accidental click, but there is no way to resume editing a track tomorrow. Let users save and reopen cut names and exact start and end frames. Check that the source audio still matches before restoring the cuts.

## Enhancement ideas

- **Make fine adjustments from the keyboard.** Let users nudge the selected cut’s start or end by one sample frame and undo a nudge or drag. Keep the loop preview aligned with the edited boundaries.
- **Open more of a foobar2000 library.** Try foobar2000’s decoders on a local WavPack track. Check that the editor opens at the captured playhead and that the preview and exported WAV contain the same selected frames.
- **Show the files actually saved.** List the final export filenames, including collision suffixes, and offer **Reveal in Explorer**. [Export summary](../src/EditorComponent.cpp#L640)
- **Import embedded WAV and AIFF markers as named cuts.** Offer an optional action to turn consecutive cue points into regions and use embedded labels when available.
- **Zoom to a selected region.** Double-click a region to fit both edges on screen with a small margin. [Current region reveal](../src/WaveformView.cpp#L394)
