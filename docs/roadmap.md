# CrateSnip roadmap

## Bugs to fix

### Reproduced on Windows

- **Preserve speaker assignments in 5.1 Ogg Vorbis exports.** A six-tone fixture sent the center tone to the front right and the LFE tone to the back right. Compare each exported speaker channel with an independent decode of the same fixture. [Export code](../src/RegionAudio.cpp#L419)
- **Export to the folder shown in the current window.** Changing the saved default in a second window can redirect the first window's next export. Test that the first window exports to its displayed folder and a newly opened window uses the updated default. [Export button](../src/EditorComponent.cpp#L573)
- **Correct low-sample-rate MP3 loop playback and duration.** A 22.05 kHz cut went silent on its second loop pass, and a separate MP3 without a Xing header reported twice its decoded length. Test that two passes of a marked cut match and that the untagged file's frame count agrees with an independent decode. [Preview source](../src/RegionAudio.cpp#L242) · [MP3 gapless metadata](../src/Gapless.cpp#L23)
- **Ignore malformed AAC gapless metadata.** A non-hex character in the `iTunSMPB` length reduced a valid 44,100-frame M4A to one frame. Test that the decoder keeps the full length when the file has a valid edit list and a malformed tag. [AAC gapless metadata](../src/Gapless.cpp#L174)
- **Play the last marked sample in one-shot previews.** With a 48 kHz source and output and 512-frame audio blocks, cuts of 513–515 frames lost an impulse on the final frame. Render two blocks through the preview transport and check that the final marked frame is heard. [Preview transport](../src/EditorComponent.cpp#L493)

### Found in the code

- **Send Pause and Resume to the foobar2000 that opened the editor.** The lookup favors a registered or default installation, so a portable player can have disabled controls or another installation can receive the commands. Test a portable-only setup and one where both copies are present. [Player lookup](../src/FoobarRemote.cpp#L8)
- **Limit AAC cleanup to CrateSnip's temporary files.** Startup deletes unlocked files matching the shared `CrateSnip-AAC-*.tmp` pattern, while CrateSnip's own filenames include a GUID. Test that cleanup removes a stale app-shaped file and preserves a similarly named unrelated file. [AAC cleanup](../src/AacAudio.cpp#L418)

## Current limitations

- **Closing the editor discards the cuts.** The close prompt protects against an accidental click, but there is no way to resume editing a track tomorrow. Let users save and reopen cut names and exact start and end frames. Check that the source audio still matches before restoring the cuts.

## Enhancement ideas

- **Make fine adjustments from the keyboard.** Let users nudge the selected cut’s start or end by one sample frame and undo a nudge or drag. Keep the loop preview aligned with the edited boundaries.
- **Open more of a foobar2000 library.** Try foobar2000’s decoders on a local WavPack track. Check that the editor opens at the captured playhead and that the preview and exported WAV contain the same selected frames.
