param(
    [string]$Preset = "build-debug",
    [switch]$RunReleaseBenchmark,
    [string]$ArtifactsRoot = "F:/AiluEngine/TestArtifacts/LinearAllocator_20261130"
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$testBin = "F:/AiluEngine/artifacts/out/test/bin/x64"
New-Item -ItemType Directory -Force -Path $ArtifactsRoot | Out-Null

Push-Location $repoRoot
try {
& cmake --build --preset $Preset --target LinearAllocatorSmoke 2>&1 | Tee-Object -FilePath (Join-Path $ArtifactsRoot "build-smoke.log")
if ($LASTEXITCODE -ne 0) {
    throw "LinearAllocatorSmoke build failed with exit code $LASTEXITCODE."
}

$config = if ($Preset -eq "build-debug") { "debug" } else { "release" }
$smoke = Join-Path $testBin "$config/LinearAllocatorSmoke.exe"
if (-not (Test-Path -LiteralPath $smoke)) {
    throw "LinearAllocatorSmoke executable was not produced: $smoke"
}
& $smoke 2>&1 | Tee-Object -FilePath (Join-Path $ArtifactsRoot "smoke-$config.log")
if ($LASTEXITCODE -ne 0) {
    throw "LinearAllocatorSmoke failed with exit code $LASTEXITCODE."
}

if ($RunReleaseBenchmark) {
    & cmake --build --preset build-release --target LinearAllocatorBenchmark 2>&1 |
        Tee-Object -FilePath (Join-Path $ArtifactsRoot "build-release-benchmark.log")
    if ($LASTEXITCODE -ne 0) {
        throw "LinearAllocatorBenchmark Release build failed with exit code $LASTEXITCODE."
    }
    $benchmark = Join-Path $testBin "release/LinearAllocatorBenchmark.exe"
    if (-not (Test-Path -LiteralPath $benchmark)) {
        throw "Release benchmark executable was not produced: $benchmark"
    }
    & $benchmark --out (Join-Path $ArtifactsRoot "benchmark-release.csv") 2>&1 |
        Tee-Object -FilePath (Join-Path $ArtifactsRoot "benchmark-release.log")
    if ($LASTEXITCODE -ne 0) {
        throw "LinearAllocatorBenchmark failed with exit code $LASTEXITCODE."
    }
}
}
finally {
    Pop-Location
}
