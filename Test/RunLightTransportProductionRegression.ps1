param(
    [Parameter(Mandatory = $true)][string]$Executable,
    [Parameter(Mandatory = $true)][string]$InputsRoot,
    [Parameter(Mandatory = $true)][string]$OutputDirectory,
    [ValidateRange(1, 128)][int]$Samples = 16,
    [ValidateRange(0, 7)][int[]]$Variants = @(0, 1, 2, 3, 4, 5, 6, 7),
    [ValidateRange(1, 3600)][int]$TimeoutSeconds = 300,
    [switch]$Glass,
    [switch]$ShadingNormal,
    [switch]$Dxr,
    [string]$PythonExecutable = 'python',
    [string]$BaselineRunDirectory = ''
)

$ErrorActionPreference = 'Stop'
$source_executable_path = (Resolve-Path -LiteralPath $Executable).Path
$inputs_root = (Resolve-Path -LiteralPath $InputsRoot).Path
if ($BaselineRunDirectory) {
    if ($Variants.Count -ne 1) { throw 'BaselineRunDirectory requires exactly one variant.' }
    $BaselineRunDirectory = (Resolve-Path -LiteralPath $BaselineRunDirectory).Path
}
$output_root = [IO.Path]::GetFullPath($OutputDirectory)
if (-not $output_root.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'OutputDirectory must be a task directory under F:\AiluEngine\TestArtifacts\.'
}
if (Test-Path -LiteralPath $output_root) { throw 'Use a fresh output directory.' }
New-Item -ItemType Directory -Path $output_root | Out-Null
$runtime_bin = Join-Path $output_root 'runtime-bin'
New-Item -ItemType Directory -Path $runtime_bin | Out-Null
Copy-Item -LiteralPath $source_executable_path -Destination $runtime_bin
Get-ChildItem -LiteralPath (Split-Path -Parent $source_executable_path) -Filter *.dll -File | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination $runtime_bin
}
$executable_path = Join-Path $runtime_bin (Split-Path -Leaf $source_executable_path)
$results = @()
$passed = $false
try {
    foreach ($variant in $Variants) {
        foreach ($version in @('baseline', 'current')) {
            if ($version -eq 'baseline' -and $BaselineRunDirectory) { continue }
            $case_name = "$version-$variant"
            $case_root = Join-Path $output_root $case_name
            New-Item -ItemType Directory -Path $case_root | Out-Null
            # Each process owns its project/cache/source copy, including when separate variant runners run concurrently.
            $case_inputs = Join-Path $output_root "fixtures\$case_name"
            $case_project = Join-Path $case_inputs 'project'
            New-Item -ItemType Directory -Path $case_project | Out-Null
            Copy-Item -LiteralPath (Join-Path $inputs_root "$version\project\LightTransport.ailuproject") -Destination $case_project
            Copy-Item -LiteralPath (Join-Path $inputs_root "$version\Engine") -Destination $case_inputs -Recurse
            $project_file = Join-Path $case_project 'LightTransport.ailuproject'
            $engine_root = Join-Path $case_inputs 'Engine\Res'
            $arguments = '"{0}" "{1}" "{2}" {3} {4}' -f $project_file, $engine_root, $case_root, $Samples, $variant
            if ($Glass) { $arguments += ' --glass' }
            if ($ShadingNormal) { $arguments += ' --shading-normal' }
            if ($Dxr) { $arguments += ' --dxr' }
            $stopwatch = [Diagnostics.Stopwatch]::StartNew()
            $process = Start-Process -FilePath $executable_path -ArgumentList $arguments -WorkingDirectory $case_root `
                -WindowStyle Hidden -RedirectStandardOutput (Join-Path $output_root "$case_name.stdout.log") `
                -RedirectStandardError (Join-Path $output_root "$case_name.stderr.log") -PassThru
            $process.Id | Set-Content -LiteralPath (Join-Path $output_root 'active-process.txt')
            while (-not $process.WaitForExit(500)) {
                if ($stopwatch.Elapsed.TotalSeconds -gt $TimeoutSeconds) {
                    Stop-Process -Id $process.Id -Force
                    throw "$case_name timed out; stopped this test's process $($process.Id)."
                }
            }
            $process.Refresh()
            $exit_code = $process.ExitCode
            $stopwatch.Stop()
            $results += [ordered]@{case=$case_name; exit_code=$exit_code; elapsed_ms=$stopwatch.Elapsed.TotalMilliseconds}
            Write-Output "$case_name exit=$exit_code elapsed_ms=$($stopwatch.ElapsedMilliseconds)"
            if ($exit_code -ne 0) { throw "$case_name failed; inspect its stdout/stderr and output directory." }
        }
        $baseline_run = if ($BaselineRunDirectory) { $BaselineRunDirectory } else { Join-Path $output_root "baseline-$variant" }
        & $PythonExecutable (Join-Path $PSScriptRoot 'LightTransportProductionCompare.py') `
            --baseline $baseline_run --current (Join-Path $output_root "current-$variant") `
            --output (Join-Path $output_root "comparison-$variant.json")
        if ($LASTEXITCODE -ne 0) { throw "Production image comparison failed for variant $variant." }
    }
    $passed = $true
}
finally {
    [ordered]@{passed=$passed; executable=$executable_path; source_executable=$source_executable_path;
        executable_sha256=(Get-FileHash -LiteralPath $executable_path).Hash;
        inputs_root=$inputs_root; baseline_run=$BaselineRunDirectory; samples=$Samples; variants=$Variants;
        glass=$Glass.IsPresent; shading_normal_fixture=$ShadingNormal.IsPresent;
        dxr=$Dxr.IsPresent; runs=$results} |
        ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $output_root 'production-regression.json') -Encoding utf8
}
