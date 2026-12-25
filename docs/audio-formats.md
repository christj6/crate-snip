# Audio format compatibility

[CrateSnip](../README.md) / Audio reference · [Tested inputs](#tested-inputs) · [Timing](#timing-alignment) · [Disk space](#temporary-files-and-space) · [Rerun the sweep](#rerun-the-sweep) · [Probe one file](testing.md#check-a-specific-file)

**For a reliable starting point, use a local PCM WAV or FLAC.** CrateSnip can also open AIFF, MP3, Ogg Vorbis, Opus, WMA and AAC in the combinations below. The launcher passes the path, tags and available playback position to the editor. CrateSnip decodes the file itself, so a track can play in foobar2000 and still fail to open here.

## If a file will not open

1. Check the codec **and** the extension. The tested `.m4a` files opened with AAC-LC and failed with Apple Lossless. For Ogg, the tested combinations were Vorbis in `.ogg` and Opus in `.opus`.
2. Read the error in the waveform area. **CrateSnip has no decoder for** the extension means no reader handles that file type. **Could not decode this** file, or **Could not open a usable audio stream**, means a reader handles the extension but could not read this file. A missing extension also prevents decoder selection. If the error mentions **temporary audio**, the file may be fine. Check the free space and permissions of the folder it names.
3. For AAC on Windows N, or if the error says **Windows could not start Media Foundation**, check the [Media Feature Pack](https://support.microsoft.com/en-us/windows/experience/platform-variants/media-feature-pack-for-windows-n). AAC decoding uses [Windows Media Foundation](https://learn.microsoft.com/en-us/windows/win32/medfound/supported-media-formats-in-media-foundation). Windows Media support also depends on the readers available on the machine.
4. If the file is intact, use a decoder that can read it to **convert a copy** to PCM WAV or FLAC. Renaming the extension leaves the encoded audio unchanged. Keep the original file.

## Preview and export

| Property | Preview | Export |
| --- | --- | --- |
| Region | Selected region, once or looped | One WAV per region in the window |
| Timing | Uses the same source-frame boundaries as export | Starts at the first selected frame and stops before the end frame |
| Output | Default stereo device | 24-bit PCM WAV at the source sample rate |
| Surround | Stereo mix for listening | All decoded channels, including LFE |

For a conventional surround layout, center and surround speakers contribute at −3 dB relative to the front left and right channels. CrateSnip omits the low-frequency effects channel (LFE) from the mix and normalizes the gains on each side. A sound present only in LFE can be silent in preview and still appear in the exported WAV.

The editor accepts 1 to 127 channels. Individual formats, readers and speaker layouts can impose tighter limits. Converting a lossy source to 24-bit WAV cannot recover detail lost during encoding.

## Tested inputs

The [Windows Release sweep](../tests/Test-AudioFormats.ps1) on [`8c84d86`](https://github.com/christj6/crate-snip/commit/8c84d86a9f062b3a3e1ba4784e26b5fce2557eda) matched all 37 expectations. **18 passed**, 15 returned **No decoder** and 4 returned **Could not open**. Each row represents a specific generated file. Other variants of the same format may behave differently.

**Pass** means the probe opened the source, rendered a cut through the preview code and wrote a readable 24-bit WAV. It checked duration, sample rate, channel count, layout where applicable and samples across the channels. It runs without playing through a physical device.

| Audio format | Extension | Result | Reader |
| --- | --- | --- | --- |
| WAV PCM 16-bit | `.wav` | **Pass** | WAV file |
| WAV PCM 24-bit | `.wav` | **Pass** | WAV file |
| WAV float 32-bit | `.wav` | **Pass** | WAV file |
| WAV PCM 24-bit 5.1 | `.wav` | **Pass** | WAV file |
| RF64 PCM 24-bit | `.wav` | Could not open | WAV file |
| Wave64 PCM 24-bit | `.w64` | No decoder | — |
| WAV IMA ADPCM | `.wav` | Could not open | WAV file |
| AIFF PCM 16-bit | `.aiff` | **Pass** | AIFF file |
| AIFF PCM 24-bit | `.aif` | **Pass** | AIFF file |
| AIFF-C float 32-bit | `.aifc` | No decoder | — |
| FLAC 16-bit | `.flac` | **Pass** | FLAC file |
| FLAC 24-bit at 96 kHz | `.flac` | **Pass** | FLAC file |
| Ogg FLAC | `.oga` | No decoder | — |
| MP3 CBR | `.mp3` | **Pass** | MP3 file |
| MP3 VBR | `.mp3` | **Pass** | MP3 file |
| MPEG Layer II | `.mp2` | No decoder | — |
| Ogg Vorbis | `.ogg` | **Pass** | Ogg-Vorbis file |
| Ogg Vorbis | `.oga` | No decoder | — |
| Ogg Opus | `.opus` | **Pass** | Opus file |
| Ogg Opus | `.ogg` | Could not open | Ogg-Vorbis file |
| WebM Opus | `.webm` | No decoder | — |
| Matroska Opus | `.mka` | No decoder | — |
| WMA v1 | `.wma` | **Pass** | Windows Media |
| WMA v2 | `.wma` | **Pass** | Windows Media |
| ASF with WMA v2 | `.asf` | **Pass** | Windows Media |
| AAC-LC in ADTS | `.aac` | **Pass** | AAC (Windows Media Foundation) |
| AAC-LC in M4A | `.m4a` | **Pass** | AAC (Windows Media Foundation) |
| AAC-LC in audio-only MP4 | `.mp4` | **Pass** | AAC (Windows Media Foundation) |
| Apple Lossless in M4A | `.m4a` | Could not open | AAC (Windows Media Foundation) |
| WavPack lossless | `.wv` | No decoder | — |
| True Audio | `.tta` | No decoder | — |
| CAF PCM | `.caf` | No decoder | — |
| AU mu-law | `.au` | No decoder | — |
| Ogg Speex | `.spx` | No decoder | — |
| Dolby AC-3 | `.ac3` | No decoder | — |
| Dolby E-AC-3 | `.eac3` | No decoder | — |
| DTS | `.dts` | No decoder | — |

### Format-specific limits

- **AIFF.** CrateSnip accepts 8-, 16-, 24- and 32-bit PCM. Convert 20-bit PCM to 24-bit AIFF or WAV. A sound chunk that extends past the file can fail at open. Export also checks that the cut ends within complete audio frames.
- **FLAC.** Export seeks to the start of the cut, and every frame within the cut must decode. Missing or damaged audio there causes an export error. Genuine silence is valid. A failed cut leaves no completed WAV for that cut.
- **AAC.** The editor tries the AAC reader for `.aac`, `.adts`, `.m4a` and `.mp4`. The ADTS case above used the `.aac` extension. The MP4 case was audio-only.
- **Windows Media.** WMA and ASF decode continuously from the start. The regression check compares a cut across a sharp change in level with a second continuous decode.

### Surround layouts

A WAV speaker mask records which speaker each channel belongs to. Separate [surround tests](testing.md#check-audio-formats) use different tones per channel to catch swapped speakers and compare the results with a separate FFmpeg decode.

- **Vorbis and Opus.** CrateSnip accounts for the difference between codec order and WAV speaker order. The focused checks cover 3.0, 5.0 and 5.1 Vorbis, plus 6.1 and 7.1 Vorbis and Opus. See [Vorbis channel order](https://xiph.org/vorbis/doc/Vorbis_I_spec.html), [Opus mappings](https://www.rfc-editor.org/rfc/rfc7845.html#section-5.1.1.2) and [WAV speaker order](https://learn.microsoft.com/en-us/windows/win32/api/mmreg/ns-mmreg-waveformatextensible).
- **FLAC.** The editor uses the [standard channel assignment or a valid explicit speaker mask](https://www.rfc-editor.org/rfc/rfc9639.html#section-8.6.2). Tests include back and side speakers in 5.0 and 5.1, with `WAVEFORMATEXTENSIBLE_CHANNEL_MASK` values `0x0607` and `0x060F` for the side variants.
- **Unlabeled surround.** For seven or eight channels without a WAV-compatible layout, CrateSnip preserves channel order and writes a zero speaker mask. The receiving application must decide how to route those channels. FLAC is an exception. A seven- or eight-channel FLAC whose explicit speaker mask is zero or invalid fails to export with **Could not read a WAV-compatible speaker layout from the FLAC**.

## Timing alignment

Some encoders add delay at the beginning and padding at the end. When the file records that information, CrateSnip uses it to put the captured playhead, waveform and cuts on the playable timeline.

- **MP3.** A usable LAME-style tag supplies the encoder delay and padding. CrateSnip accounts for a further 529 samples of decoder delay. It counts complete MPEG audio frames when possible, including files with missing or stale Xing/Info counts. APEv2 and ID3v1 tags can follow the last frame. When counting fails, header data or a decoder estimate may determine duration.
- **M4A and MP4.** CrateSnip checks the `iTunSMPB` tag and track edit list. Edit-list times are converted to decoded sample frames.
- **Missing metadata.** Without usable timing records, CrateSnip leaves the decoded interval intact. This includes raw ADTS AAC and many untagged MP3s.

In an earlier comparison with FFmpeg, the test signal began one second into each file. The results below describe those encodings. See [how to measure an onset](testing.md#check-a-specific-file).

| Test signal | Before timing correction | After |
| --- | --- | --- |
| FLAC, Ogg Vorbis and Opus | Matched the reference | Matched |
| Tagged CBR and VBR MP3 | 1,105 samples late | Matched |
| Tagged MP3 at 22.05 kHz | 1,105 samples late, twice the expected duration | Matched |
| AAC in M4A at 44.1 and 48 kHz | 1,024 samples late | Matched |
| Raw ADTS AAC and MP3 without a LAME tag | Matched the reference | Unchanged |

### MP3 preview alignment

CrateSnip indexes complete standard-rate MP3s and reuses the index while the file is unchanged. Preview and export decode a short lead-in before the cut to restore decoder state. Cuts near the start can decode from the beginning. Overlapping cuts share decoded audio during export.

If damage prevents indexing, preview and export fall back to continuous decoding. The zoomed-in waveform can still be off by one encoded MP3 frame, or 1,152 samples for MPEG-1 Layer III. Audition the boundary before exporting. A damaged region can fail while other regions still export.

## Temporary files and space

AAC, Windows Media and low-rate MP3s can take longer to open because CrateSnip decodes them into temporary PCM audio. Standard-rate MP3 preview and export can cache selected ranges. The editor prepares previews of every format on a worker and reuses a nearby in-memory window for MP3 loops of up to 4,096 frames.

Allow about **21 MB per minute** of stereo PCM at 44.1 kHz, or **10.6 MB** at 22.05 kHz. The estimate is four bytes × sample rate × channels × seconds. An hour of stereo at 44.1 kHz takes about 1.27 GB in the temporary folder, in addition to space for exported WAVs.

The legacy name `CrateSnip-AAC-<uuid>.tmp` in `%TEMP%` is shared by several decoders. Windows normally deletes the file when its handle closes. After a power loss, startup cleanup looks for the exact generated name, including a 32-character lowercase version 4 UUID without dashes. Files held open by active editors are protected.

Unfinished exports use `.cratesnip-<uuid>.tmp` in the destination folder. A later export to that folder checks for leftovers. Finished WAVs are separate from both kinds of temporary files.

## Rerun the sweep

[Build the Release test executable](testing.md#build-and-run-the-tests) and put `ffmpeg.exe` and `ffprobe.exe` on `PATH`. From the repository root, run the following in PowerShell.

```powershell
.\tests\Test-AudioFormats.ps1 | Format-Table Format, Extension, Expected, Result -AutoSize
```

The script flags any difference from the expected result, including a newly supported format. See [testing and benchmarks](testing.md) for focused checks, known probe limitations and how to update this table.
