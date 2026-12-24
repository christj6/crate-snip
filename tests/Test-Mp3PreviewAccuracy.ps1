param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Release',

    [string] $BuildDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build'),

    [string] $Mp3Path,

    [switch] $NearEnd
)

$ErrorActionPreference = 'Stop'
$tester = Join-Path $BuildDirectory "CrateSnipTests_artefacts\$Configuration\CrateSnipTests.exe"
if (-not (Test-Path -LiteralPath $tester -PathType Leaf)) {
    throw 'Build CrateSnipTests with CRATE_SNIP_BUILD_TESTS=ON first. See docs/audio-formats.md.'
}

$generated = $null
try {
    if ($Mp3Path) {
        $fixture = (Resolve-Path -LiteralPath $Mp3Path).ProviderPath
    }
    else {
        $generated = Join-Path ([IO.Path]::GetTempPath()) ("CrateSnip-Mp3Preview-" + [Guid]::NewGuid().ToString('N') + '.mp3')
        $fixture = $generated
        $ffmpeg = (Get-Command ffmpeg.exe -CommandType Application).Source
        $signal = if ($NearEnd) {
            'aevalsrc=0.35*sin(2*PI*(173*t+0.45*t*t))+0.10*sin(2*PI*613*t)|0.30*sin(2*PI*(211*t+0.68*t*t))+0.10*sin(2*PI*810*t):s=44100:d=180'
        } else {
            'aevalsrc=floor(t/2)*0.8*sin(2*PI*351*t)|floor(t/2)*0.65*sin(2*PI*571*t):s=44100:d=4'
        }
        & $ffmpeg -hide_banner -loglevel error -nostdin -f lavfi -i $signal -c:a libmp3lame -b:a 192k -write_xing 1 $fixture
        if ($LASTEXITCODE -ne 0) {
            throw 'Could not generate the MP3 preview fixture.'
        }
    }

    $arguments = @('--probe-mp3-preview-accuracy', $fixture)
    if ($NearEnd) {
        $arguments += '--near-end'
    }
    $json = & $tester @arguments
    $exitCode = $LASTEXITCODE
    if ($json) {
        ($json -join [Environment]::NewLine) | ConvertFrom-Json
    }
    if ($exitCode -ne 0) {
        throw 'MP3 preview accuracy failed. Every preview and WAV must match the continuous decode.'
    }

    # The generated fixture has an attack at two seconds. Other files may not.
    if ($generated -and -not $NearEnd) {
        $columns = & $tester --probe-waveform-alignment $fixture
        if ($LASTEXITCODE -ne 0) {
            throw ("The zoomed waveform moved the attack away from the continuous decode.`n" + ($columns -join "`n"))
        }
    }
}
finally {
    if ($generated -and (Test-Path -LiteralPath $generated -PathType Leaf)) {
        Remove-Item -LiteralPath $generated
    }
}
