#requires -Version 7.2
param([Parameter(Mandatory)][string] $tool_dll,[Parameter(Mandatory)][string] $package,[Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference='Stop'
if(Test-Path -LiteralPath $evidence_root){throw 'Choose fresh runtime evidence'}
$null=New-Item -ItemType Directory -Path $evidence_root
$source_hashes=@{};Get-ChildItem $package -Recurse -File | ForEach-Object {$source_hashes[$_.FullName]=(Get-FileHash $_.FullName).Hash}
& dotnet $tool_dll prepare-run $package (Join-Path $evidence_root 'isolated runs') (Join-Path $evidence_root 'run.json')
if($LASTEXITCODE -ne 0){throw 'Private runtime preparation failed'}
$run=(Get-Content (Join-Path $evidence_root 'run.json') -Raw | ConvertFrom-Json).run
$config_path=Join-Path $run 'EngineConfig.json';$config=Get-Content $config_path -Raw | ConvertFrom-Json
$config.isMultiThreadRender=$false;$config.enable_graphics_job=$false
$config | ConvertTo-Json -Depth 12 | Set-Content $config_path
$start=[Diagnostics.ProcessStartInfo]::new((Join-Path $run 'Player.exe'));$start.UseShellExecute=$false
$start.WorkingDirectory=$run;$start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
foreach($arg in @('--e2e-capture','1','2',(Join-Path $evidence_root 'frames.csv'))){$start.ArgumentList.Add($arg)}
# Process-local clean PATH; packaged DLLs resolve from executable directory. No developer SDK fallback.
$start.Environment['PATH']=(Join-Path $env:SystemRoot 'System32')+';'+$env:SystemRoot
foreach($key in @($start.Environment.Keys)){if($key -like 'AILU_*'){$start.Environment.Remove($key) | Out-Null}}
$p=[Diagnostics.Process]::new();$p.StartInfo=$start;$result='FAIL';$exit_code=$null;$timed_out=$false
$record=@{schema=1;executable=$start.FileName;cwd=$run;arguments=@($start.ArgumentList);path=$start.Environment['PATH'];visual='USER_SKIPPED';timeout_seconds=600}
try {
    $null=$p.Start();$record.pid=$p.Id;$record.start_utc=[DateTime]::UtcNow.ToString('o')
    $stdout=$p.StandardOutput.ReadToEndAsync();$stderr=$p.StandardError.ReadToEndAsync();$deadline=[DateTime]::UtcNow.AddSeconds(600)
    while(-not $p.WaitForExit(1000)){
        if([DateTime]::UtcNow -gt $deadline){$timed_out=$true;$p.Kill($true);$p.WaitForExit();break}
    }
    $exit_code=$p.ExitCode
    [IO.File]::WriteAllText((Join-Path $evidence_root 'stdout.log'),$stdout.GetAwaiter().GetResult())
    [IO.File]::WriteAllText((Join-Path $evidence_root 'stderr.log'),$stderr.GetAwaiter().GetResult())
    $log=Join-Path $run 'FileAppender_log.txt'
    $text=if(Test-Path $log){Get-Content $log -Raw}else{''}
    $record.scene_loaded=$text.Contains('Player startup scene loaded:')
    $record.shutdown_logged=$text.Contains('FrameResourceManager shutdown.')
    if($exit_code -ne 0 -or $timed_out){throw "Official Player capture exit=$exit_code timeout=$timed_out"}
    $frames=@(Import-Csv (Join-Path $evidence_root 'frames.csv'))
    if($frames.Count -ne 3 -or -not $record.scene_loaded -or -not $record.shutdown_logged){throw 'Missing bounded-frame/lifecycle evidence'}
    foreach($path in $source_hashes.Keys){if((Get-FileHash $path).Hash -ne $source_hashes[$path]){throw "Source package changed: $path"}}
    $record.frame_count=$frames.Count;$record.source_bytes_unchanged=$true;$result='PASS'
}
finally {
    $record.result=$result;$record.exit_code=$exit_code;$record.timed_out=$timed_out;$record.end_utc=[DateTime]::UtcNow.ToString('o')
    $record | ConvertTo-Json -Depth 8 | Set-Content (Join-Path $evidence_root 'runtime-result.json')
    $p.Dispose()
}
Write-Output "$result moved Player official bounded-frame run; no manual input"
