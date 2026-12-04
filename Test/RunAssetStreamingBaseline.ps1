#Requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $binary_directory,
    [Parameter(Mandatory)][string] $output_directory,
    [ValidateRange(1, 20)][int] $repetitions = 3,
    [string[]] $tests = @('AssetPathSmoke', 'ResourceRegistrationSmoke', 'AssetPersistenceSmoke', 'BuildAssetGraphSmoke',
        'CookPipelineSmoke', 'WidgetAssetValidationSmoke', 'ScriptResourceGraphSmoke', 'ScriptAssetReferenceSmoke')
)
$ErrorActionPreference = 'Stop'
$output_directory = [IO.Path]::GetFullPath($output_directory)
$artifact_parent = [IO.Path]::GetFullPath('F:/AiluEngine/TestArtifacts/')
if (-not $output_directory.StartsWith($artifact_parent, [StringComparison]::OrdinalIgnoreCase) -or (Test-Path -LiteralPath $output_directory)) {
    throw 'Use a fresh task-specific directory under F:/AiluEngine/TestArtifacts.'
}
$binary_directory = (Resolve-Path -LiteralPath $binary_directory).Path
$source_root = Split-Path $PSScriptRoot -Parent
$template_root = Join-Path $source_root 'Engine/Res/ProjTemplate'
$null = New-Item -ItemType Directory -Path $output_directory
$results = [Collections.Generic.List[object]]::new()
foreach ($test in $tests) {
    for ($iteration = 1; $iteration -le $repetitions; ++$iteration) {
        $run_root = Join-Path $output_directory "$test-$iteration"
        $null = New-Item -ItemType Directory -Path $run_root, "$run_root/temp"
        $arguments = switch ($test) {
            'AssetPathSmoke' { @() }
            'ResourceRegistrationSmoke' { @("$run_root/fixture") }
            'AssetPersistenceSmoke' { @("$run_root/fixture", $template_root) }
            'BuildAssetGraphSmoke' { @($run_root) }
            'CookPipelineSmoke' { @($run_root) }
            'ShaderCookUriSmoke' { @("$run_root/fixture") }
            'WidgetAssetValidationSmoke' { @("$run_root/fixture") }
            'ScriptResourceGraphSmoke' { @("$run_root/fixture", $template_root) }
            'ScriptAssetReferenceSmoke' { @("$run_root/fixture") }
            default { throw "Unknown baseline test: $test" }
        }
        $executable = Join-Path $binary_directory "$test.exe"
        $start_info = [Diagnostics.ProcessStartInfo]::new()
        $start_info.FileName = $executable
        $start_info.WorkingDirectory = $run_root
        $start_info.UseShellExecute = $false
        $start_info.CreateNoWindow = $true
        $start_info.RedirectStandardOutput = $true
        $start_info.RedirectStandardError = $true
        $start_info.Environment['TEMP'] = "$run_root/temp"
        $start_info.Environment['TMP'] = "$run_root/temp"
        foreach ($argument in $arguments) { $start_info.ArgumentList.Add($argument) }
        $process = [Diagnostics.Process]::new()
        $process.StartInfo = $start_info
        $timer = [Diagnostics.Stopwatch]::StartNew()
        try {
            if (-not $process.Start()) { throw "Could not start $test" }
            $stdout = $process.StandardOutput.ReadToEndAsync()
            $stderr = $process.StandardError.ReadToEndAsync()
            $timed_out = -not $process.WaitForExit(60000)
            if ($timed_out) { $process.Kill($true); $process.WaitForExit() }
            $timer.Stop()
            $stdout.GetAwaiter().GetResult() | Set-Content "$run_root/stdout.log" -Encoding utf8
            $stderr.GetAwaiter().GetResult() | Set-Content "$run_root/stderr.log" -Encoding utf8
            $result = [ordered]@{test=$test; iteration=$iteration; executable=$executable; arguments=@($arguments);
                working_directory=$run_root; exit_code=$process.ExitCode; timed_out=$timed_out; process_wall_ms=$timer.Elapsed.TotalMilliseconds}
            $results.Add($result)
            "$test iteration=$iteration exit=$($process.ExitCode) wall_ms=$([math]::Round($timer.Elapsed.TotalMilliseconds, 2))"
        }
        finally { $process.Dispose() }
    }
}
$results | ConvertTo-Json -Depth 8 | Set-Content "$output_directory/results.json" -Encoding utf8
$summary = foreach ($test in $tests) {
    $samples = @($results | Where-Object test -EQ $test)
    $times = @($samples.process_wall_ms | Sort-Object)
    [ordered]@{test=$test; repetitions=$samples.Count; failures=@($samples | Where-Object { $_.exit_code -ne 0 -or $_.timed_out }).Count;
        median_process_wall_ms=$times[[int][math]::Floor($times.Count/2)]; max_process_wall_ms=$times[-1];
        metric='fresh-process smoke wall time; not asset CPU time, DDC cold/warm time, or payload measurement'}
}
$summary | ConvertTo-Json -Depth 5 | Set-Content "$output_directory/summary.json" -Encoding utf8
if (@($results | Where-Object { $_.exit_code -ne 0 -or $_.timed_out }).Count -gt 0) { exit 1 }
