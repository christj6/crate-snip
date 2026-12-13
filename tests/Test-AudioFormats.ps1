param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Release',

    [string] $BuildDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build'),

    [switch] $WmaCutsOnly,
    [switch] $VorbisSurroundOnly,
    [switch] $Surround61And71Only,
    [switch] $Mp3TimingOnly
)

$ErrorActionPreference = 'Stop'
$focusedChecks = @($WmaCutsOnly, $VorbisSurroundOnly, $Surround61And71Only, $Mp3TimingOnly | Where-Object { $_ })
if ($focusedChecks.Count -gt 1) {
    throw 'Select one focused audio check at a time.'
}
$compareReferences = $VorbisSurroundOnly -or $Surround61And71Only -or $Mp3TimingOnly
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

function New-AudioFixture ([string] $File, [string] $Format, [string[]] $EncoderOptions,
                           [string] $Signal = $stereoSignal, [string] $ChannelLayout = '') {
    [pscustomobject]@{
        File = $File
        Format = $Format
        EncoderOptions = $EncoderOptions
        Signal = $Signal
        ChannelLayout = $ChannelLayout
    }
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
    New-AudioFixture 'rf64.wav' 'RF64 PCM 24-bit' @('-c:a', 'pcm_s24le', '-rf64', 'always')
    New-AudioFixture 'wave64.w64' 'Wave64 PCM 24-bit' @('-c:a', 'pcm_s24le', '-f', 'w64')
    New-AudioFixture 'ima.wav' 'WAV IMA ADPCM' @('-c:a', 'adpcm_ima_wav')
    New-AudioFixture 'pcm16.aiff' 'AIFF PCM 16-bit' @('-c:a', 'pcm_s16be')
    New-AudioFixture 'pcm24.aif' 'AIFF PCM 24-bit' @('-c:a', 'pcm_s24be', '-f', 'aiff')
    New-AudioFixture 'float32.aifc' 'AIFF-C float 32-bit' @('-c:a', 'pcm_f32be', '-f', 'aiff')
    New-AudioFixture 'lossless16.flac' 'FLAC 16-bit' @('-c:a', 'flac', '-sample_fmt', 's16')
    New-AudioFixture 'lossless24.flac' 'FLAC 24-bit at 96 kHz' @('-c:a', 'flac', '-ar', '96000', '-sample_fmt', 's32', '-bits_per_raw_sample', '24')
    New-AudioFixture 'ogg-lossless.oga' 'Ogg FLAC' @('-c:a', 'flac', '-f', 'ogg')
    New-AudioFixture 'constant.mp3' 'MP3 CBR' @('-c:a', 'libmp3lame', '-b:a', '192k')
    New-AudioFixture 'variable.mp3' 'MP3 VBR' @('-c:a', 'libmp3lame', '-q:a', '2')
    New-AudioFixture 'layer2.mp2' 'MPEG Layer II' @('-c:a', 'mp2', '-b:a', '192k')
    New-AudioFixture 'vorbis.ogg' 'Ogg Vorbis' @('-c:a', 'libvorbis')
    New-AudioFixture 'vorbis.oga' 'Ogg Vorbis' @('-c:a', 'libvorbis', '-f', 'ogg')
    New-AudioFixture 'opus.opus' 'Ogg Opus' @('-c:a', 'libopus', '-f', 'ogg')
    New-AudioFixture 'opus.ogg' 'Ogg Opus' @('-c:a', 'libopus', '-f', 'ogg')
    New-AudioFixture 'opus.webm' 'WebM Opus' @('-c:a', 'libopus', '-f', 'webm')
    New-AudioFixture 'opus.mka' 'Matroska Opus' @('-c:a', 'libopus', '-f', 'matroska')
    New-AudioFixture 'windows1.wma' 'WMA v1' @('-c:a', 'wmav1') -Signal $wmaSignal
    New-AudioFixture 'windows2.wma' 'WMA v2' @('-c:a', 'wmav2') -Signal $wmaSignal
    New-AudioFixture 'windows2.asf' 'ASF with WMA v2' @('-c:a', 'wmav2') -Signal $wmaSignal
    New-AudioFixture 'aac-lc.aac' 'AAC-LC in ADTS' @('-c:a', 'aac', '-profile:a', 'aac_low', '-f', 'adts')
    New-AudioFixture 'aac-lc.m4a' 'AAC-LC in M4A' @('-c:a', 'aac', '-profile:a', 'aac_low', '-f', 'ipod')
    New-AudioFixture 'aac-lc.mp4' 'AAC-LC in audio-only MP4' @('-c:a', 'aac', '-profile:a', 'aac_low', '-f', 'mp4')
    New-AudioFixture 'alac.m4a' 'Apple Lossless in M4A' @('-c:a', 'alac', '-f', 'ipod')
    New-AudioFixture 'wavpack.wv' 'WavPack lossless' @('-c:a', 'wavpack')
    New-AudioFixture 'true-audio.tta' 'True Audio' @('-c:a', 'tta')
    New-AudioFixture 'pcm.caf' 'CAF PCM' @('-c:a', 'pcm_s16le', '-f', 'caf')
    New-AudioFixture 'mulaw.au' 'AU mu-law' @('-c:a', 'pcm_mulaw', '-f', 'au')
    New-AudioFixture 'speex.spx' 'Ogg Speex' @('-c:a', 'libspeex', '-ar', '16000', '-ac', '1', '-f', 'ogg')
    New-AudioFixture 'dolby.ac3' 'Dolby AC-3' @('-c:a', 'ac3', '-f', 'ac3')
    New-AudioFixture 'dolby.eac3' 'Dolby E-AC-3' @('-c:a', 'eac3', '-f', 'eac3')
    New-AudioFixture 'dts.dts' 'DTS' @('-c:a', 'dca', '-strict', '-2', '-f', 'dts')
)

if ($WmaCutsOnly) {
    $cases = @($cases | Where-Object { [IO.Path]::GetExtension($_.File) -in '.wma', '.asf' })
}
elseif ($VorbisSurroundOnly) {
    $cases = @(New-AudioFixture 'vorbis-surround.ogg' 'Ogg Vorbis 5.1' @('-c:a', 'libvorbis') -Signal $surroundSignal -ChannelLayout '5.1')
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
    if ($focusedChecks.Count -eq 1) {
        $failures = @($rows.Values | Where-Object { $_.Result -ne 'Pass' })
        if ($failures.Count -gt 0) {
            $details = $failures | ForEach-Object { "$($_.Format) ($($_.Result)): $($_.Details)" }
            $check = if ($WmaCutsOnly) { 'WMA cut' }
                     elseif ($VorbisSurroundOnly) { '5.1 Vorbis' }
                     elseif ($Surround61And71Only) { '6.1 and 7.1 surround' }
                     else { 'MP3 timing' }
            throw ("$check regression test failed.`n" + ($details -join "`n"))
        }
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
