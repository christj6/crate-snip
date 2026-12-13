param(
    [ValidateSet('Debug', 'Release')]
    [string] $Configuration = 'Release',

    [string] $BuildDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'build'),

    [ValidateRange(1, 20)]
    [int] $Iterations = 3,

    [string] $Mp3Path,

    [switch] $AllowMismatch
)

$ErrorActionPreference = 'Stop'
$tester = Join-Path $BuildDirectory "CrateSnipTests_artefacts\$Configuration\CrateSnipTests.exe"
if (-not (Test-Path -LiteralPath $tester -PathType Leaf)) {
    throw 'Build CrateSnipTests with CRATE_SNIP_BUILD_TESTS=ON first. See docs/audio-formats.md.'
}

$scratch = Join-Path ([IO.Path]::GetTempPath()) ("CrateSnip-Mp3Benchmark-" + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $scratch | Out-Null

try {
    if ($Mp3Path) {
        $fixture = (Resolve-Path -LiteralPath $Mp3Path).ProviderPath
    }
    else {
        $fixture = Join-Path $scratch 'benchmark.mp3'
        $ffmpeg = (Get-Command ffmpeg.exe -CommandType Application).Source
        $signal = 'aevalsrc=0.35*sin(2*PI*(173*t+0.45*t*t))+0.10*sin(2*PI*613*t)|0.30*sin(2*PI*(211*t+0.68*t*t))+0.10*sin(2*PI*810*t):s=44100:d=180'
        & $ffmpeg -hide_banner -loglevel error -nostdin -f lavfi -i $signal -c:a libmp3lame -b:a 192k $fixture
        if ($LASTEXITCODE -ne 0) {
            throw 'Could not generate the three-minute MP3 fixture.'
        }
    }

    $json = & $tester --benchmark-mp3-batch $fixture $scratch $Iterations
    if ($LASTEXITCODE -ne 0) {
        throw "The MP3 batch probe failed with exit code $LASTEXITCODE."
    }
    $results = @(($json -join [Environment]::NewLine) | ConvertFrom-Json)
    $results

    $failedExports = @($results | Where-Object { $_.Error })
    if ($failedExports.Count -gt 0) {
        throw ($failedExports.Error -join [Environment]::NewLine)
    }
    if (!$AllowMismatch -and @($results | Where-Object { $_.MismatchedSamples -ne 0 }).Count -gt 0) {
        throw 'One or more exported samples differ from the continuous decode.'
    }
}
finally {
    foreach ($file in Get-ChildItem -LiteralPath $scratch -File -Force) {
        Remove-Item -LiteralPath $file.FullName
    }
    if (-not (Get-ChildItem -LiteralPath $scratch -Force | Select-Object -First 1)) {
        Remove-Item -LiteralPath $scratch
    }
}
