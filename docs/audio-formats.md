# Audio format compatibility

The Windows Release build passed 18 of 37 codec and container combinations in this sweep. Each row represents one generated audio file.

CrateSnip’s foobar2000 launcher passes the file path, track metadata, and the playhead when available. The standalone editor uses Windows Media Foundation for AAC and JUCE’s readers for the other supported formats. AAC and Windows Media are decoded to temporary PCM when opened. For Windows Media, decoding continuously from frame zero keeps the waveform, preview, and export aligned at nonzero positions. Windows removes the temporary file when the editor closes, even after an app crash. A power loss or system crash can leave a `CrateSnip-AAC-<uuid>.tmp` cache file in `%TEMP%`. Startup cleanup checks for the exact generated name format, including a 32-character lowercase version 4 UUID without dashes. The decoded audio takes about 21 MB per minute of stereo. Windows N editions need the Media Feature Pack for AAC. [Windows AAC support](https://learn.microsoft.com/en-us/windows/win32/medfound/supported-media-formats-in-media-foundation) · [Media Feature Pack](https://support.microsoft.com/en-us/windows/experience/platform-variants/media-feature-pack-for-windows-n)

## Tested inputs

**Pass** means CrateSnip opened the file, rendered a selected region through the preview code, and exported a readable 24-bit WAV. The probe checks the WAV’s length, sample rate, channel count, and multichannel speaker layout. It compares every exported channel to the source. It compares the preview with a stereo mix of the source channels, because preview mixes three or more channels down to stereo. The 5.1 WAV fixture has a distinct tone on each of its six channels. For WMA and ASF, the probe compares a nonzero cut that straddles an attack with a separate continuous decode from frame zero. The test runs without opening the editor or using an audio device.

**No decoder** means CrateSnip has no reader for that extension. **Could not open** means a reader handles the extension but could not return a usable audio stream for the test file. The editor and the sweep use the same explanation and name the readers tried when available.

| Audio format | Extension | Result | Reader |
| --- | --- | --- | --- |
| WAV PCM 16-bit | `.wav` | Pass | WAV file |
| WAV PCM 24-bit | `.wav` | Pass | WAV file |
| WAV float 32-bit | `.wav` | Pass | WAV file |
| WAV PCM 24-bit 5.1 | `.wav` | Pass | WAV file |
| RF64 PCM 24-bit | `.wav` | Could not open | WAV file |
| Wave64 PCM 24-bit | `.w64` | No decoder | — |
| WAV IMA ADPCM | `.wav` | Could not open | WAV file |
| AIFF PCM 16-bit | `.aiff` | Pass | AIFF file |
| AIFF PCM 24-bit | `.aif` | Pass | AIFF file |
| AIFF-C float 32-bit | `.aifc` | No decoder | — |
| FLAC 16-bit | `.flac` | Pass | FLAC file |
| FLAC 24-bit at 96 kHz | `.flac` | Pass | FLAC file |
| Ogg FLAC | `.oga` | No decoder | — |
| MP3 CBR | `.mp3` | Pass | MP3 file |
| MP3 VBR | `.mp3` | Pass | MP3 file |
| MPEG Layer II | `.mp2` | No decoder | — |
| Ogg Vorbis | `.ogg` | Pass | Ogg-Vorbis file |
| Ogg Vorbis | `.oga` | No decoder | — |
| Ogg Opus | `.opus` | Pass | Opus file |
| Ogg Opus | `.ogg` | Could not open | Ogg-Vorbis file |
| WebM Opus | `.webm` | No decoder | — |
| Matroska Opus | `.mka` | No decoder | — |
| WMA v1 | `.wma` | Pass | Windows Media |
| WMA v2 | `.wma` | Pass | Windows Media |
| ASF with WMA v2 | `.asf` | Pass | Windows Media |
| AAC-LC in ADTS | `.aac` | Pass | AAC (Windows Media Foundation) |
| AAC-LC in M4A | `.m4a` | Pass | AAC (Windows Media Foundation) |
| AAC-LC in audio-only MP4 | `.mp4` | Pass | AAC (Windows Media Foundation) |
| Apple Lossless in M4A | `.m4a` | Could not open | AAC (Windows Media Foundation) |
| WavPack lossless | `.wv` | No decoder | — |
| True Audio | `.tta` | No decoder | — |
| CAF PCM | `.caf` | No decoder | — |
| AU mu-law | `.au` | No decoder | — |
| Ogg Speex | `.spx` | No decoder | — |
| Dolby AC-3 | `.ac3` | No decoder | — |
| Dolby E-AC-3 | `.eac3` | No decoder | — |
| DTS | `.dts` | No decoder | — |

The RF64 fixture was recognized as WAV, but the reader did not report a usable audio stream. WMA results use the Windows Media reader available on the test machine. FLAC export requires decodable audio through the end of each cut. A cut with missing frames reports an error and leaves no finished WAV. The regression suite tests truncated audio and genuine silence. The AIFF reader handles 8-, 16-, 24-, and 32-bit PCM. CrateSnip rejects other AIFF sample depths, including 20-bit PCM, with a message that recommends converting the file to 24-bit AIFF or WAV.

AIFF export checks that each cut ends within the complete frames of the sound-data chunk. A chunk declared to extend beyond the physical end of the file is reported as truncated when the source opens.

## Timing alignment

MP3 and AAC encoders add silence at the start of a file and pad the end, and record how much. foobar2000 removes it, so its playhead counts from the first real sample. CrateSnip reads the same records and trims the same amount, so the playhead marker, the waveform, previews, and exports line up with what you heard in foobar2000:

- **MP3:** the LAME tag's encoder delay plus the decoder's 529 samples, and the padding. The length comes from the recorded frame count, which also corrects JUCE reporting double the length of 22.05 and 24 kHz MP3s.
- **M4A and MP4:** iTunes' `iTunSMPB` tag, or the track's edit list.

Files without these records (raw `.aac`, MP3s with no LAME tag) aren't trimmed, which matches FFmpeg.

Measured with a tone that starts at exactly 1 second, against FFmpeg, which trims the same way as foobar2000:

| File | Before trimming | After |
| --- | --- | --- |
| FLAC, Ogg Vorbis, Opus | Exact | Exact |
| MP3 CBR and VBR, LAME tag | 1105 samples (25 ms) late | Exact |
| MP3 at 22.05 kHz | 1105 samples late, double length | Exact |
| AAC in M4A, at 44.1 and 48 kHz | 1024 samples (23 ms) late | Exact |
| Raw AAC (ADTS), MP3 without LAME tag | Same as FFmpeg | Same as FFmpeg |

To measure files yourself, encode the same signal several ways and compare where the first loud sample lands:

```powershell
.\build\CrateSnipTests_artefacts\Release\CrateSnipTests.exe --probe-onsets 'reference.wav' 'encoded.mp3' 'encoded.m4a'
```

## Rerun the sweep

From the repository root, with `ffmpeg.exe` and `ffprobe.exe` on `PATH`, run the following in PowerShell. The script generates short test tones and removes them when finished. CrateSnip itself does not use FFmpeg for decoding.

```powershell
cmake -S . -B build -DCRATE_SNIP_BUILD_TESTS=ON
cmake --build build --config Release --target CrateSnipTests
.\tests\Test-AudioFormats.ps1 | Format-Table -AutoSize
```

The sweep fails if any fixture's result differs from the one recorded for it in `Test-AudioFormats.ps1`, including a format that unexpectedly passes or a fixture FFmpeg can't generate. When a reader change is meant to alter a result, update the fixture's `-Expected` value and the table above together.

Use the `-WmaCutsOnly` switch on `Test-AudioFormats.ps1` to run only the WMA and ASF cut checks. The command exits with an error if any fixture fails.

Use `-VorbisSurroundOnly` to check 3.0, 5.0, and 5.1 Ogg Vorbis separately. CrateSnip maps these Vorbis layouts to WAV speaker order and mixes every speaker except LFE into the stereo preview. The regression compares both preview channels with the expected stereo mix, and compares the exported speaker mask and every exported channel against an independent FFmpeg decode. [Vorbis channel order](https://xiph.org/vorbis/doc/Vorbis_I_spec.html) · [WAV speaker order](https://learn.microsoft.com/en-us/windows/win32/api/mmreg/ns-mmreg-waveformatextensible)

Use `-Surround61And71Only` to check WAV export from 6.1 FLAC, 7.1 FLAC, 6.1 and 7.1 Opus, and 6.1 and 7.1 Ogg Vorbis, along with native 6.1 and 7.1 WAV controls. Each speaker has a distinct tone, and the probe compares the exported WAV's speaker mask and samples with an independent decode. For seven- and eight-channel FLAC, CrateSnip uses the standard layout or a complete speaker mask supplied by the file. For seven- and eight-channel sources without a WAV-compatible speaker layout, CrateSnip preserves the channel order and writes an explicit zero speaker mask. [FLAC channel masks](https://www.rfc-editor.org/rfc/rfc9639.html#section-8.6.2) · [Opus channel mappings](https://www.rfc-editor.org/rfc/rfc7845.html#section-5.1.1.2) · [WAV speaker order](https://learn.microsoft.com/en-us/windows/win32/api/mmreg/ns-mmreg-waveformatextensible)

Use `-Flac51LayoutsOnly` to check 5.0 and 5.1 FLAC export with the back speakers and with an explicit side-speaker mask, `WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x0607` or `0x060F`. The probe compares the exported WAV's speaker mask and samples with an independent decode. CrateSnip preserves a valid explicit speaker mask for three to six channels and uses the standard layout when the tag does not supply a usable one.

Use `-Mp3TimingOnly` to run the MP3 duration and loop regressions. The probe compares CrateSnip's frame counts with FFmpeg-decoded WAVs, checks a standard-rate preview and export near the end of the track, and checks two passes through a nonzero low-rate loop. CrateSnip counts complete audio frames to get the duration of standard-rate MP3s, whether or not they have a Xing or Info header. The count may end at an APEv2 tag, an ID3v1 tag, or both. With any other data after the last frame, the duration comes from the header's frame count, or from the complete frames when that count is missing, zero, or too large for the file. Without a header, JUCE's reader estimates it. It also counts frames in MPEG-2 and MPEG-2.5 MP3s and decodes them continuously into the temporary PCM cache. A 22.05 kHz stereo cache uses about 10.6 MB per minute.

### MP3 preview alignment

For standard-rate MP3s with a complete frame index, preview and export start near the cut with a short preroll that restores the decoder's bit reservoir and synthesis state. They decode forward from that point to keep cuts aligned at encoded frame boundaries. The zoomed-in waveform reads the same index through a decoder that reopens near each position, because JUCE’s own MP3 seek can land one frame (1,152 samples) away from a continuous decode. A cut with too few frames before it for the preroll decodes from the beginning of the file. The other cuts in its batch still seek. CrateSnip scans the file once when it opens and reuses the index and duration until the file changes. It falls back to continuous decoding when the stream cannot be indexed, such as a truncated file. The zoomed-in waveform of such a file still uses JUCE’s seek. If damage makes some cuts unreadable, the rest of the batch still exports. The editor prepares MP3 previews on a worker. One-shots and longer loops read temporary PCM through the buffered transport, and short loops reuse a nearby window in memory.

Run the boundary regression with the Release test executable built and FFmpeg available.

```powershell
.\tests\Test-Mp3PreviewAccuracy.ps1
```

The test compares a one-shot preview, 4,096- and 4,097-frame loops, and their exported WAVs with a separate continuous decode. It tests the exact boundary and one sample on each side, including multiple loop passes. It also draws the zoomed-in waveform at three positions one frame apart and checks that the attack stays within one pixel of the continuous decode.

### MP3 batch export benchmark

Run the benchmark with the Release test executable built and FFmpeg available.

```powershell
.\tests\Benchmark-Mp3Exports.ps1 -Iterations 3
```

The script generates a three-minute stereo MP3 at 44.1 kHz and 192 kbps. Use `-Mp3Path` to run against the same saved fixture on two builds. Timings include decoding, WAV writing, and publishing. The script checks the exported WAVs against a continuous JUCE decode written at the same 24-bit precision. The baseline used commit `442c5f3` with the benchmark harness.

| Batch | Before | After |
| --- | ---: | ---: |
| Ten 100 ms cuts near 1 second, median of 3 | 0.235 s | 0.101 s |
| Ten 100 ms cuts near 177 seconds, median of 3 | 8.993 s | 0.746 s |
| Seven overlapping, out-of-order cuts, one run | 3.250 s | 0.911 s |

All 590,940 samples checked per build matched the continuous decode exactly. The current exporter packs the selected ranges into temporary PCM, sharing audio for overlapping cuts and skipping storage for the gaps between them. It writes cuts in the requested order.

On a generated ten-minute stereo MP3 at 44.1 kHz and 128 kbps, the median time for ten cuts near the end fell from about 1.73 s to 0.11 s. All exported samples matched a continuous decode. On the same file, the first late preview prepared in about 17 ms, including the index scan. Use `Test-Mp3PreviewAccuracy.ps1 -NearEnd -Mp3Path <file>` to measure preparation time and check preview and WAV samples near a late encoded frame boundary.

### Short MP3 loop preview benchmark

Generate a four-second MP3 and run the Release test executable from the repo root.

```powershell
$fixture = Join-Path ([IO.Path]::GetTempPath()) ('CrateSnip-loop-' + [guid]::NewGuid() + '.mp3')
$signal = 'aevalsrc=0.5*sin(2*PI*(347*t+0.8*t*t))|0.4*sin(2*PI*(449*t+0.5*t*t)):s=44100:d=4'
ffmpeg.exe -hide_banner -loglevel error -f lavfi -i $signal -c:a libmp3lame -b:a 192k $fixture
.\build\CrateSnipTests_artefacts\Release\CrateSnipTests.exe --benchmark-mp3-loops $fixture 3
```

The benchmark starts each loop at frame 93,000 and reports the time to prepare and attach it, plus the time to attach it to a 44.1 kHz transport using 512-frame blocks. These are medians of three runs on the same MP3. The baseline used commit `79e34b3` with the benchmark probe.

| Loop size | Total setup before | Total setup after | Attachment before | Attachment after |
| ---: | ---: | ---: | ---: | ---: |
| 1 frame | 1,834.84 ms | 9.16 ms | 1,834.29 ms | 0.02 ms |
| 8 frames | 218.35 ms | 9.23 ms | 217.94 ms | 0.01 ms |
| 32 frames | 64.96 ms | 8.19 ms | 64.55 ms | 0.02 ms |
| 512 frames | 16.95 ms | 8.18 ms | 16.55 ms | 0.01 ms |

The editor prepares MP3 loops of up to 4,096 frames on a worker and retains a nearby PCM window for subsequent edits. The benchmark compares 49,152 rendered samples with a continuous decode and checks that the worker applies the latest bounds after cancellation and rapid edits.

### Checking a specific file

To check a specific file, pass its path directly to the test executable.

```powershell
.\build\CrateSnipTests_artefacts\Release\CrateSnipTests.exe --probe-formats 'C:\Music\sample.m4a'
```
