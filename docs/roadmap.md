# CrateSnip roadmap

## Current limitations

- **Retrying a partial export duplicates completed cuts.** If one cut fails, **Export All** reports the error. Running the whole batch again creates suffixed copies of the WAVs that already succeeded. Add a **Retry failed cuts** action. A batch with two successful cuts and one failure should produce just one new WAV after the failure is fixed.
- **Different file-open failures look the same in the editor.** For example, CrateSnip has no reader for WavPack (`.wv`), while the AAC reader recognizes `.m4a` but cannot decode Apple Lossless. Show which case occurred and include the reader name when available. Both cases have fixtures in the [audio format sweep](audio-formats.md#tested-inputs).
- **Closing the editor discards the cuts.** The close prompt protects against an accidental click, but there is no way to resume editing a track tomorrow. Let users save and reopen cut names and exact start and end frames. Check that the source audio still matches before restoring the cuts.

## Enhancement ideas

- **Make fine adjustments from the keyboard.** Let users nudge the selected cut’s start or end by one sample frame and undo a nudge or drag. Keep the loop preview aligned with the edited boundaries.
- **Open more of a foobar2000 library.** Try foobar2000’s decoders on a local WavPack track. Check that the editor opens at the captured playhead and that the preview and exported WAV contain the same selected frames.
- **Check every exported surround channel.** The format sweep checks the channel count of a 5.1 WAV but compares sample values for only the first two channels. Give each channel a distinct test signal and verify all six after export so a swapped or silent channel is caught.
