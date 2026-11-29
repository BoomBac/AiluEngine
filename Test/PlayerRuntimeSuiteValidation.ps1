#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $inspector,
    [Parameter(Mandatory)][string] $ailu_build,
    [string] $source_root = 'F:/AiluEngine/AiluBenchmark/NeonSurvivor/runs/standard_002/ailu/build',
    [string] $historical_logs = 'F:/AiluEngine/AiluBenchmark/NeonSurvivor/runs/standard_002/ailu/logs',
    [string] $output_directory = (Join-Path 'F:/AiluEngine/TestArtifacts/player-delivery-authoring/m1' ('historical-' +
        [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8)))
)

$ErrorActionPreference = 'Stop'
$source_root = [IO.Path]::GetFullPath($source_root)
$output_directory = [IO.Path]::GetFullPath($output_directory)
if (-not $output_directory.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Evidence must remain below F:/AiluEngine/TestArtifacts.'
}
if (Test-Path -LiteralPath $output_directory) { throw 'Evidence directory must be new.' }
$null = New-Item -ItemType Directory -Path $output_directory

function Capture([string] $executable, [string[]] $arguments, [string] $working_directory) {
    $start_info = [Diagnostics.ProcessStartInfo]::new()
    $start_info.FileName = (Resolve-Path -LiteralPath $executable).Path
    foreach ($argument in $arguments) { $start_info.ArgumentList.Add($argument) }
    $start_info.WorkingDirectory = $working_directory
    $start_info.UseShellExecute = $false
    $start_info.CreateNoWindow = $true
    $start_info.RedirectStandardOutput = $true
    $start_info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::new()
    $process.StartInfo = $start_info
    try {
        if (-not $process.Start()) { throw "Could not start $executable" }
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(60000)) {
            $process.Kill($true)
            $process.WaitForExit()
            throw "Static tool timed out: $executable"
        }
        return [ordered]@{ exit_code = $process.ExitCode; stdout = $stdout.GetAwaiter().GetResult(); stderr = $stderr.GetAwaiter().GetResult() }
    }
    finally { $process.Dispose() }
}

function ReadPeHeader([string] $path) {
    $stream = [IO.File]::OpenRead($path)
    $reader = [IO.BinaryReader]::new($stream)
    try {
        if ($stream.Length -lt 64 -or $reader.ReadUInt16() -ne 0x5A4D) { throw "Missing DOS header: $path" }
        $stream.Position = 0x3C
        $pe_offset = $reader.ReadUInt32()
        if ($pe_offset -gt $stream.Length - 26) { throw "Invalid PE offset: $path" }
        $stream.Position = $pe_offset
        if ($reader.ReadUInt32() -ne 0x4550) { throw "Missing PE signature: $path" }
        $machine = $reader.ReadUInt16()
        $stream.Position = $pe_offset + 24
        $magic = $reader.ReadUInt16()
        return [ordered]@{ machine = ('0x{0:x4}' -f $machine); optional_header_magic = ('0x{0:x4}' -f $magic);
            windows_x64 = ($machine -eq 0x8664 -and $magic -eq 0x20B) }
    }
    finally { $reader.Dispose() }
}

function SnapshotPackage([string] $source, [string] $destination, [bool] $skip_rebuilt) {
    $null = New-Item -ItemType Directory -Path $destination
    $files = [Collections.Generic.List[object]]::new()
    foreach ($file in Get-ChildItem -LiteralPath $source -Recurse -File -Force) {
        $relative = [IO.Path]::GetRelativePath($source, $file.FullName)
        if ($skip_rebuilt -and ($relative -split '[\\/]', 2)[0] -eq 'rebuilt') { continue }
        if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw "Snapshot source cannot be a link: $($file.FullName)" }
        $target = Join-Path $destination $relative
        $null = [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
        $source_hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        [IO.File]::Copy($file.FullName, $target, $false)
        $copy_hash = (Get-FileHash -LiteralPath $target -Algorithm SHA256).Hash.ToLowerInvariant()
        $after_hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($source_hash -ne $copy_hash -or $source_hash -ne $after_hash) { throw "Snapshot hash changed: $relative" }
        $files.Add([ordered]@{ path = $relative.Replace('\', '/'); size = $file.Length; sha256 = $copy_hash })
    }
    return $files.ToArray()
}

$results = [Collections.Generic.List[object]]::new()
$failure = $null
try {
    foreach ($sample in @(
        @{ name = 'bad'; source = $source_root; skip_rebuilt = $true; missing = 5; historical = 'cook_second.json' },
        @{ name = 'rebuilt'; source = (Join-Path $source_root 'rebuilt'); skip_rebuilt = $false; missing = 0; historical = 'cook_rebuilt.json' }
    )) {
        $sample_output = Join-Path $output_directory $sample.name
        $snapshot = Join-Path $sample_output 'snapshot'
        $files = @(SnapshotPackage $sample.source $snapshot $sample.skip_rebuilt)
        $files | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $sample_output 'files-sha256.json') -Encoding utf8
        $player_path = Join-Path $snapshot 'Player.exe'
        $engine_path = Join-Path $snapshot 'Engine_d.dll'
        $player_pe = ReadPeHeader $player_path
        $engine_pe = ReadPeHeader $engine_path
        if (-not $player_pe.windows_x64 -or -not $engine_pe.windows_x64) { throw 'Frozen samples must be Windows x64 PE files.' }
        $inspection = Capture $inspector @('inspect', $player_path, $engine_path) $sample_output
        $inspection | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $sample_output 'inspect-process.json') -Encoding utf8
        $pairing = $inspection.stdout | ConvertFrom-Json -Depth 8
        if (@($pairing.missingImports).Count -ne $sample.missing -or [bool]$pairing.passed -ne ($sample.missing -eq 0)) {
            throw "Frozen $($sample.name) imports did not reproduce the expected missing-export count $($sample.missing)."
        }
        if (($sample.missing -eq 0 -and $inspection.exit_code -ne 0) -or ($sample.missing -gt 0 -and $inspection.exit_code -eq 0)) {
            throw 'Import inspection exit code contradicts its static result.'
        }
        if ($sample.name -eq 'bad') {
            $reference_path = Join-Path $historical_logs 'player_abi.json'
            $reference = Get-Content -Raw -LiteralPath $reference_path | ConvertFrom-Json -Depth 16
            $difference = @(Compare-Object @($reference.missing_engine_exports | Sort-Object) @($pairing.missingImports | Sort-Object))
            if ($difference.Count -ne 0) { throw 'Frozen bad sample does not reproduce the same five historically recorded symbols.' }
        }
        $verify_path = Join-Path $sample_output 'verify-current.json'
        $verify = Capture $ailu_build @('verify', '--package', $snapshot, '--report', $verify_path) $sample_output
        $verify | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $sample_output 'verify-process.json') -Encoding utf8
        $verify_result = if (Test-Path -LiteralPath $verify_path) { Get-Content -Raw -LiteralPath $verify_path | ConvertFrom-Json -Depth 16 } else { $null }
        $historical_path = Join-Path $historical_logs $sample.historical
        $historical = $null
        if (Test-Path -LiteralPath $historical_path) {
            [IO.File]::Copy($historical_path, (Join-Path $sample_output 'historical-build-report.json'), $false)
            $historical = Get-Content -Raw -LiteralPath $historical_path | ConvertFrom-Json -Depth 16
        }
        $results.Add([ordered]@{
            sample = $sample.name; source = $sample.source; snapshot = $snapshot; file_count = $files.Count
            player = @{ name = 'Player.exe'; pe = $player_pe; sha256 = (Get-FileHash -LiteralPath $player_path).Hash.ToLowerInvariant() }
            engine = @{ name = 'Engine_d.dll'; pe = $engine_pe; sha256 = (Get-FileHash -LiteralPath $engine_path).Hash.ToLowerInvariant() }
            configuration = 'Debug DLL import name; legacy embedded component provenance unknown'
            missing_engine_exports = @($pairing.missingImports); import_inspection_passed = [bool]$pairing.passed
            current_verify_exit = $verify.exit_code; current_verify = $verify_result
            historical_report_path = $historical_path; historical_build_report = $historical
            note = 'Static samples only. The bad sample is expected to fail import inspection; no Player was started.'
        })
    }
    $abi_report = Join-Path $historical_logs 'player_abi.json'
    if (Test-Path -LiteralPath $abi_report) {
        [IO.File]::Copy($abi_report, (Join-Path $output_directory 'historical-player-abi.json'), $false)
    }
}
catch { $failure = $_.Exception.Message }
finally {
    @{ schema = 1; passed = ($null -eq $failure); failure = $failure; samples = $results.ToArray();
        scope = 'Copied immutable samples, PE architecture, SHA256, Engine imports/exports and existing Verify; no graphics or execution of Player' } |
        ConvertTo-Json -Depth 24 | Set-Content -LiteralPath (Join-Path $output_directory 'report.json') -Encoding utf8
}
if ($failure) { throw $failure }
Write-Output "PlayerRuntimeSuiteValidation PASS: $output_directory"
