param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Release',

    [string] $BuildDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build'),

    [switch] $WmaCutsOnly,
    [switch] $VorbisSurroundOnly,
    [switch] $Surround61And71Only,
    [switch] $Flac51LayoutsOnly,
    [switch] $Mp3TimingOnly
)

$ErrorActionPreference = 'Stop'
$focusedChecks = @($WmaCutsOnly, $VorbisSurroundOnly, $Surround61And71Only, $Flac51LayoutsOnly, $Mp3TimingOnly | Where-Object { $_ })
if ($focusedChecks.Count -gt 1) {
    throw 'Select one focused audio check at a time.'
}
$compareReferences = $VorbisSurroundOnly -or $Surround61And71Only -or $Flac51LayoutsOnly -or $Mp3TimingOnly
$ffmpeg = (Get-Command ffmpeg.exe -CommandType Application).Source
$ffprobe = (Get-Command ffprobe.exe -CommandType Application).Source
$tester = Join-Path $BuildDirectory "CrateSnipTests_artefacts\$Configuration\CrateSnipTests.exe"
if (-not (Test-Path -LiteralPath $tester -PathType Leaf)) {
    throw 'Build CrateSnipTests with CRATE_SNIP_BUILD_TESTS=ON first. See docs/audio-formats.md.'
}

$stereoSignal = 'aevalsrc=0.15*sin(2*PI*220*t)|0.10*sin(2*PI*330*t):s=48000:d=1'
# Put an attack halfway through the source so a nonzero-start cut catches seek errors.
$wmaSignal = 'aevalsrc=floor(t/2)*0.8*sin(2*PI*351*t)|floor(t/2)*0.65*sin(2*PI*571*t):s=44100:d=4'
# FL, FR, FC, LFE, BL and BR each get a different tone in the 5.1 fixture.
$surroundTones = (220, 330, 440, 55, 550, 660 | ForEach-Object { "0.15*sin(2*PI*$($_)*t)" }) -join '|'
$surroundSignal = "aevalsrc=${surroundTones}:c=5.1:s=48000:d=1"

# Expected is the result this fixture should produce. The script fails when any result differs,
# including an unexpected Pass, so update the expectation and docs/audio-formats.md together.
function New-AudioFixture ([string] $File, [string] $Format, [string[]] $EncoderOptions,
                           [string] $Signal = $stereoSignal, [string] $ChannelLayout = '',
                           [ValidateSet('Pass', 'No decoder', 'Could not open')] [string] $Expected = 'Pass',
                           [ValidateSet('', 'Missing', 'Zero', 'TooSmall', 'TooLarge')] [string] $XingCount = '') {
    [pscustomobject]@{
        File = $File
        Format = $Format
        EncoderOptions = $EncoderOptions
        Signal = $Signal
        ChannelLayout = $ChannelLayout
        Expected = $Expected
        XingCount = $XingCount
    }
}

# Change only the Xing or Info frame count. Keep the audio and encoder delay and padding intact.
function Edit-XingCount ([string] $Path, [string] $Change) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    $text = [Text.Encoding]::GetEncoding(28591).GetString($bytes, 0, [Math]::Min($bytes.Length, 4096))
    $tag = [regex]::Match($text, 'Xing|Info')
    if (-not $tag.Success -or -not ($bytes[$tag.Index + 7] -band 1)) {
        throw "$([IO.Path]::GetFileName($Path)) has no frame count to change."
    }
    $count = $tag.Index + 8
    if ($Change -ne 'Missing') {
        $value = switch ($Change) { 'Zero' { 0 } 'TooSmall' { 3 } 'TooLarge' { 0x55555555 } }
        $encodedCount = [BitConverter]::GetBytes([Net.IPAddress]::HostToNetworkOrder([int]$value))
        [Array]::Copy($encodedCount, 0, $bytes, $count, 4)
    }
    else {
        # The fields after an absent count move up. 144 bytes cover them and the LAME tag.
        $bytes[$tag.Index + 7] = $bytes[$tag.Index + 7] -band 0xFE
        [Array]::Copy($bytes, $count + 4, $bytes, $count, 144)
    }
    [IO.File]::WriteAllBytes($Path, $bytes)
}

function Invoke-FormatProbe ([string[]] $ProbeArguments) {
    $json = & $tester @ProbeArguments
    if ($LASTEXITCODE -ne 0) {
        throw "The CrateSnip format probe failed with exit code $LASTEXITCODE."
    }
    ($json -join [Environment]::NewLine) | ConvertFrom-Json
}

$cases = @(
    New-AudioFixture 'pcm16.wav' 'WAV PCM 16-bit' @('-c:a', 'pcm_s16le')
    New-AudioFixture 'pcm24.wav' 'WAV PCM 24-bit' @('-c:a', 'pcm_s24le')
    New-AudioFixture 'float32.wav' 'WAV float 32-bit' @('-c:a', 'pcm_f32le')
    New-AudioFixture 'surround.wav' 'WAV PCM 24-bit 5.1' @('-c:a', 'pcm_s24le') -Signal $surroundSignal -ChannelLayout '5.1'
    New-AudioFixture 'rf64.wav' 'RF64 PCM 24-bit' @('-c:a', 'pcm_s24le', '-rf64', 'always') -Expected 'Could not open'
    New-AudioFixture 'wave64.w64' 'Wave64 PCM 24-bit' @('-c:a', 'pcm_s24le', '-f', 'w64') -Expected 'No decoder'
    New-AudioFixture 'ima.wav' 'WAV IMA ADPCM' @('-c:a', 'adpcm_ima_wav') -Expected 'Could not open'
    New-AudioFixture 'pcm16.aiff' 'AIFF PCM 16-bit' @('-c:a', 'pcm_s16be')
    New-AudioFixture 'pcm24.aif' 'AIFF PCM 24-bit' @('-c:a', 'pcm_s24be', '-f', 'aiff')
    New-AudioFixture 'float32.aifc' 'AIFF-C float 32-bit' @('-c:a', 'pcm_f32be', '-f', 'aiff') -Expected 'No decoder'
    New-AudioFixture 'lossless16.flac' 'FLAC 16-bit' @('-c:a', 'flac', '-sample_fmt', 's16')
    New-AudioFixture 'lossless24.flac' 'FLAC 24-bit at 96 kHz' @('-c:a', 'flac', '-ar', '96000', '-sample_fmt', 's32', '-bits_per_raw_sample', '24')
    New-AudioFixture 'ogg-lossless.oga' 'Ogg FLAC' @('-c:a', 'flac', '-f', 'ogg') -Expected 'No decoder'
    New-AudioFixture 'constant.mp3' 'MP3 CBR' @('-c:a', 'libmp3lame', '-b:a', '192k')
    New-AudioFixture 'variable.mp3' 'MP3 VBR' @('-c:a', 'libmp3lame', '-q:a', '2')
    New-AudioFixture 'layer2.mp2' 'MPEG Layer II' @('-c:a', 'mp2', '-b:a', '192k') -Expected 'No decoder'
    New-AudioFixture 'vorbis.ogg' 'Ogg Vorbis' @('-c:a', 'libvorbis')
    New-AudioFixture 'vorbis.oga' 'Ogg Vorbis' @('-c:a', 'libvorbis', '-f', 'ogg') -Expected 'No decoder'
    New-AudioFixture 'opus.opus' 'Ogg Opus' @('-c:a', 'libopus', '-f', 'ogg')
    New-AudioFixture 'opus.ogg' 'Ogg Opus' @('-c:a', 'libopus', '-f', 'ogg') -Expected 'Could not open'
    New-AudioFixture 'opus.webm' 'WebM Opus' @('-c:a', 'libopus', '-f', 'webm') -Expected 'No decoder'
    New-AudioFixture 'opus.mka' 'Matroska Opus' @('-c:a', 'libopus', '-f', 'matroska') -Expected 'No decoder'
    New-AudioFixture 'windows1.wma' 'WMA v1' @('-c:a', 'wmav1') -Signal $wmaSignal
    New-AudioFixture 'windows2.wma' 'WMA v2' @('-c:a', 'wmav2') -Signal $wmaSignal
    New-AudioFixture 'windows2.asf' 'ASF with WMA v2' @('-c:a', 'wmav2') -Signal $wmaSignal
    New-AudioFixture 'aac-lc.aac' 'AAC-LC in ADTS' @('-c:a', 'aac', '-profile:a', 'aac_low', '-f', 'adts')
    New-AudioFixture 'aac-lc.m4a' 'AAC-LC in M4A' @('-c:a', 'aac', '-profile:a', 'aac_low', '-f', 'ipod')
    New-AudioFixture 'aac-lc.mp4' 'AAC-LC in audio-only MP4' @('-c:a', 'aac', '-profile:a', 'aac_low', '-f', 'mp4')
    New-AudioFixture 'alac.m4a' 'Apple Lossless in M4A' @('-c:a', 'alac', '-f', 'ipod') -Expected 'Could not open'
    New-AudioFixture 'wavpack.wv' 'WavPack lossless' @('-c:a', 'wavpack') -Expected 'No decoder'
    New-AudioFixture 'true-audio.tta' 'True Audio' @('-c:a', 'tta') -Expected 'No decoder'
    New-AudioFixture 'pcm.caf' 'CAF PCM' @('-c:a', 'pcm_s16le', '-f', 'caf') -Expected 'No decoder'
    New-AudioFixture 'mulaw.au' 'AU mu-law' @('-c:a', 'pcm_mulaw', '-f', 'au') -Expected 'No decoder'
    New-AudioFixture 'speex.spx' 'Ogg Speex' @('-c:a', 'libspeex', '-ar', '16000', '-ac', '1', '-f', 'ogg') -Expected 'No decoder'
    New-AudioFixture 'dolby.ac3' 'Dolby AC-3' @('-c:a', 'ac3', '-f', 'ac3') -Expected 'No decoder'
    New-AudioFixture 'dolby.eac3' 'Dolby E-AC-3' @('-c:a', 'eac3', '-f', 'eac3') -Expected 'No decoder'
    New-AudioFixture 'dts.dts' 'DTS' @('-c:a', 'dca', '-strict', '-2', '-f', 'dts') -Expected 'No decoder'
)

if ($WmaCutsOnly) {
    $cases = @($cases | Where-Object { [IO.Path]::GetExtension($_.File) -in '.wma', '.asf' })
}
elseif ($VorbisSurroundOnly) {
    # Vorbis orders three channels FL, FC, FR and five channels FL, FC, FR, BL, BR.
    $tones = 220, 330, 440, 550, 660 | ForEach-Object { "0.15*sin(2*PI*$($_)*t)" }
    $signal30 = "aevalsrc=$($tones[0..2] -join '|'):c=3.0:s=48000:d=1"
    $signal50 = "aevalsrc=$($tones -join '|'):c=5.0:s=48000:d=1"
    $cases = @(
        New-AudioFixture 'vorbis-surround.ogg' 'Ogg Vorbis 5.1' @('-c:a', 'libvorbis') -Signal $surroundSignal -ChannelLayout '5.1'
        New-AudioFixture 'vorbis-30.ogg' 'Ogg Vorbis 3.0' @('-c:a', 'libvorbis') -Signal $signal30 -ChannelLayout '3.0'
        New-AudioFixture 'vorbis-50.ogg' 'Ogg Vorbis 5.0' @('-c:a', 'libvorbis') -Signal $signal50 -ChannelLayout '5.0'
    )
}
elseif ($Flac51LayoutsOnly) {
    # FFmpeg's 5.1 uses the back speakers (WAV mask 0x3F). 5.1(side) uses the side speakers (0x60F).
    $flacOptions = @('-c:a', 'flac', '-sample_fmt', 's32', '-bits_per_raw_sample', '24')
    $signal50 = "aevalsrc=$((220, 330, 440, 550, 660 | ForEach-Object { "0.15*sin(2*PI*$($_)*t)" }) -join '|'):c=5.0:s=48000:d=1"
    $sideSignal = $surroundSignal.Replace(':c=5.1:', ':c=5.1(side):')
    $cases = @(
        New-AudioFixture 'surround51.flac' 'FLAC 5.1' $flacOptions -Signal $surroundSignal -ChannelLayout '5.1'
        New-AudioFixture 'surround51-side.flac' 'FLAC 5.1 tagged with side speakers' ($flacOptions + @('-metadata', 'WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x060F')) -Signal $sideSignal -ChannelLayout '5.1(side)'
        New-AudioFixture 'surround50.flac' 'FLAC 5.0' $flacOptions -Signal $signal50 -ChannelLayout '5.0'
        New-AudioFixture 'surround50-side.flac' 'FLAC 5.0 tagged with side speakers' ($flacOptions + @('-metadata', 'WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x0607')) -Signal $signal50.Replace(':c=5.0:', ':c=5.0(side):') -ChannelLayout '5.0(side)'
    )
}
elseif ($Surround61And71Only) {
    $tones = 220, 330, 440, 55, 550, 660, 770, 880 | ForEach-Object { "0.15*sin(2*PI*$($_)*t)" }
    # FFmpeg's 6.1 order is FL, FR, FC, LFE, BC, SL, SR. Its 7.1 order uses BL, BR, SL, SR after LFE.
    $signal61 = "aevalsrc=$($tones[0..6] -join '|'):c=6.1:s=48000:d=1"
    $signal61Back = "aevalsrc=$($tones[0..6] -join '|'):c=6.1(back):s=48000:d=1"
    $signal71 = "aevalsrc=$($tones -join '|'):c=7.1:s=48000:d=1"
    $flacOptions = @('-c:a', 'flac', '-sample_fmt', 's32', '-bits_per_raw_sample', '24')
    $taggedFlacOptions = $flacOptions + @('-metadata', 'WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x013F')
    $cases = @(
        New-AudioFixture 'surround61.wav' 'WAV PCM 24-bit 6.1' @('-c:a', 'pcm_s24le') -Signal $signal61 -ChannelLayout '6.1'
        New-AudioFixture 'surround71.wav' 'WAV PCM 24-bit 7.1' @('-c:a', 'pcm_s24le') -Signal $signal71 -ChannelLayout '7.1'
        New-AudioFixture 'surround61.flac' 'FLAC 6.1' $flacOptions -Signal $signal61 -ChannelLayout '6.1'
        New-AudioFixture 'surround61-back.flac' 'FLAC 6.1 with explicit back speakers' $taggedFlacOptions -Signal $signal61Back -ChannelLayout '6.1(back)'
        New-AudioFixture 'surround71.flac' 'FLAC 7.1' $flacOptions -Signal $signal71 -ChannelLayout '7.1'
        New-AudioFixture 'surround61.opus' 'Ogg Opus 6.1' @('-c:a', 'libopus', '-mapping_family', '1') -Signal $signal61 -ChannelLayout '6.1'
        New-AudioFixture 'surround71.opus' 'Ogg Opus 7.1' @('-c:a', 'libopus', '-mapping_family', '1') -Signal $signal71 -ChannelLayout '7.1'
        New-AudioFixture 'surround61.ogg' 'Ogg Vorbis 6.1' @('-c:a', 'libvorbis') -Signal $signal61 -ChannelLayout '6.1'
        New-AudioFixture 'surround71.ogg' 'Ogg Vorbis 7.1' @('-c:a', 'libvorbis') -Signal $signal71 -ChannelLayout '7.1'
    )
}
elseif ($Mp3TimingOnly) {
    $taggedSignal = $wmaSignal.Replace('s=44100', 's=22050')
    $cases = @(
        New-AudioFixture 'mp3-22050-tagged.mp3' 'MP3 22.05 kHz with gapless metadata' @('-c:a', 'libmp3lame', '-b:a', '64k') -Signal $taggedSignal
        New-AudioFixture 'mp3-22050-vbr-tagless.mp3' 'MP3 22.05 kHz VBR without a Xing header' @('-c:a', 'libmp3lame', '-q:a', '4', '-write_xing', '0', '-id3v2_version', '0') -Signal $taggedSignal
        New-AudioFixture 'mp3-44100-vbr-tagless.mp3' 'MP3 44.1 kHz VBR without a Xing header' @('-c:a', 'libmp3lame', '-q:a', '4', '-write_xing', '0', '-id3v2_version', '0') -Signal 'sine=frequency=437:sample_rate=44100:duration=9'
        New-AudioFixture 'mp3-44100-vbr-no-count.mp3' 'MP3 44.1 kHz VBR with no Xing frame count' @('-c:a', 'libmp3lame', '-q:a', '4') -Signal $wmaSignal -XingCount Missing
        New-AudioFixture 'mp3-44100-vbr-zero-count.mp3' 'MP3 44.1 kHz VBR with a zero Xing frame count' @('-c:a', 'libmp3lame', '-q:a', '4') -Signal $wmaSignal -XingCount Zero
        New-AudioFixture 'mp3-44100-vbr-small-count.mp3' 'MP3 44.1 kHz VBR with a stale short Xing count' @('-c:a', 'libmp3lame', '-q:a', '4') -Signal $wmaSignal -XingCount TooSmall
        New-AudioFixture 'mp3-44100-vbr-large-count.mp3' 'MP3 44.1 kHz VBR with an impossible Xing count' @('-c:a', 'libmp3lame', '-q:a', '4') -Signal $wmaSignal -XingCount TooLarge
        foreach ($rate in 22050, 8000, 48000) {
            $signal = "aevalsrc=0.4*sin(2*PI*351*t)|0.25*sin(2*PI*571*t):s=$($rate):d=4"
            $encoder = @('-c:a', 'libmp3lame', '-b:a', '64k', '-write_xing', '0', '-id3v2_version', '0')
            New-AudioFixture "mp3-$rate-tagless.mp3" "MP3 $rate Hz without gapless metadata" $encoder -Signal $signal
        }
    )
}

$root = Join-Path ([IO.Path]::GetTempPath()) ('CrateSnip-formats-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root | Out-Null
$reference = Join-Path $root 'decoded-reference.wav'
$rows = [ordered]@{}
$encoded = [System.Collections.Generic.List[string]]::new()

try {
    foreach ($case in $cases) {
        $path = Join-Path $root $case.File
        $row = [pscustomobject]@{
            Format = $case.Format
            Extension = [IO.Path]::GetExtension($case.File)
            Codec = ''
            Expected = $case.Expected
            Result = 'Fixture unavailable'
            Decoder = ''
            Details = ''
        }
        $rows.Add($case.File, $row)

        $encoderOptions = $case.EncoderOptions
        $diagnostic = & $ffmpeg -hide_banner -loglevel error -nostdin -f lavfi -i $case.Signal @encoderOptions $path 2>&1
        if ($LASTEXITCODE -ne 0) {
            $row.Details = ($diagnostic | Select-Object -First 1 | Out-String).Trim()
            continue
        }

        $codec = & $ffprobe -v error -select_streams a:0 -show_entries stream=codec_name -of default=noprint_wrappers=1:nokey=1 $path
        if ($LASTEXITCODE -ne 0 -or -not $codec) {
            $row.Details = 'FFprobe could not verify the fixture codec.'
            continue
        }
        $row.Codec = [string]$codec
        if ($case.ChannelLayout) {
            $layout = & $ffprobe -v error -select_streams a:0 -show_entries stream=channel_layout -of default=noprint_wrappers=1:nokey=1 $path
            if ($LASTEXITCODE -ne 0 -or $layout -ne $case.ChannelLayout) {
                $row.Details = "FFprobe could not verify the $($case.ChannelLayout) speaker layout."
                continue
            }
        }
        $encoded.Add($path)
    }

    if ($encoded.Count -gt 0) {
        $results = if ($compareReferences) {
            $probe = if ($Mp3TimingOnly) { '--probe-mp3-timing' } else { '--probe-format-reference' }
            foreach ($path in $encoded) {
                & $ffmpeg -hide_banner -loglevel error -nostdin -y -i $path -map 0:a:0 -c:a pcm_f32le $reference
                if ($LASTEXITCODE -ne 0) {
                    throw "FFmpeg could not decode the reference WAV for $([IO.Path]::GetFileName($path))."
                }
                # Decode the reference first, because FFmpeg needs the frame count to trim the padding.
                $change = ($cases | Where-Object { $_.File -eq [IO.Path]::GetFileName($path) }).XingCount
                if ($change) {
                    Edit-XingCount $path $change
                }
                Invoke-FormatProbe -ProbeArguments @($probe, $path, $reference)
            }
        }
        else {
            Invoke-FormatProbe -ProbeArguments (@('--probe-formats') + $encoded.ToArray())
        }
        foreach ($result in $results) {
            $row = $rows[$result.file]
            $row.Result = $result.status
            $row.Decoder = $result.decoder
            $row.Details = $result.details
        }
    }
    $failures = @($rows.Values | Where-Object { $_.Result -ne $_.Expected })
    if ($failures.Count -gt 0) {
        $details = $failures | ForEach-Object {
            "$($_.Format) $($_.Extension): expected $($_.Expected), got $($_.Result). $($_.Details)".TrimEnd()
        }
        $check = if ($WmaCutsOnly) { 'WMA cut' }
                 elseif ($VorbisSurroundOnly) { 'Vorbis surround' }
                 elseif ($Surround61And71Only) { '6.1 and 7.1 surround' }
                 elseif ($Flac51LayoutsOnly) { '5.1 FLAC layout' }
                 elseif ($Mp3TimingOnly) { 'MP3 timing' }
                 else { 'Format sweep' }
        throw ("$check regression test failed.`n" + ($details -join "`n"))
    }
    $rows.Values
}
finally {
    if (Test-Path -LiteralPath $reference -PathType Leaf) {
        Remove-Item -LiteralPath $reference
    }
    foreach ($case in $cases) {
        $path = Join-Path $root $case.File
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            Remove-Item -LiteralPath $path
        }
    }
    if (-not (Get-ChildItem -LiteralPath $root -Force | Select-Object -First 1)) {
        Remove-Item -LiteralPath $root
    }
}
