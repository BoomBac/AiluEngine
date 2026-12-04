#requires -Version 7.2
[CmdletBinding()]
param(
    [ValidateSet('BuildMinimal', 'BuildOwner', 'Tests', 'OwnerTests', 'BuildDebug', 'BuildPublic')][string] $mode = 'Tests',
    [string] $suite_root = 'F:\AiluEngine\Parallel\ai-native-gameplay-20261204'
)
$ErrorActionPreference = 'Stop'
$task_name = 'native-physics'
$manifest = Get-Content -LiteralPath (Join-Path $suite_root "tasks\$task_name.json") -Raw | ConvertFrom-Json
$source_root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if ($source_root -ne [IO.Path]::GetFullPath($manifest.worktree)) {
    throw 'Runner must belong to the manifest worktree'
}
$run = Join-Path $manifest.tests ("m1-{0}-{1}" -f $mode.ToLowerInvariant(), (Get-Date -Format 'yyyyMMddTHHmmssffff'))
New-Item -ItemType Directory -Path $run | Out-Null
$wrapper = Join-Path $source_root 'Scripts\Parallel\PeripheralWorkspace.ps1'
$receipts = [Collections.Generic.List[object]]::new()
function InvokeCheck([string] $name, [string[]] $wrapper_args) {
    $start_info = [Diagnostics.ProcessStartInfo]::new((Get-Command pwsh).Source)
    $start_info.WorkingDirectory = $source_root
    $start_info.UseShellExecute = $false
    $start_info.CreateNoWindow = $true
    $start_info.RedirectStandardOutput = $true
    $start_info.RedirectStandardError = $true
    foreach ($argument in @('-NoProfile', '-File', $wrapper, '-suite_root', $suite_root, '-task', $task_name) + $wrapper_args) {
        $start_info.ArgumentList.Add($argument)
    }
    $process = [Diagnostics.Process]::Start($start_info)
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    $process.WaitForExit()
    $stdout_path = Join-Path $run "$name.stdout.log"
    $stderr_path = Join-Path $run "$name.stderr.log"
    [IO.File]::WriteAllText($stdout_path, $stdout.GetAwaiter().GetResult())
    [IO.File]::WriteAllText($stderr_path, $stderr.GetAwaiter().GetResult())
    $code = $process.ExitCode
    $process.Dispose()
    $receipt = @{ name = $name; exit_code = $code; arguments = $wrapper_args; stdout = $stdout_path; stderr = $stderr_path }
    $receipts.Add($receipt)
    $receipts | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $run 'results.json') -Encoding utf8
    Write-Output "$name exit=$code evidence=$stdout_path"
    Get-Content -LiteralPath $stdout_path -Tail 5
    if ($code) {
        Get-Content -LiteralPath $stderr_path -Tail 12
        throw "$name failed (exit $code)"
    }
}
$bin = Join-Path $manifest.binaries 'out\test\bin\x64\debug'
if ($mode -in @('BuildMinimal', 'BuildOwner')) {
    $targets = @('Physics3DSceneSmoke', 'Physics3DWorldSmoke', 'Physics3DSerializationSmoke', 'AutomationSessionSmoke', 'Test')
    if ($mode -eq 'BuildOwner') {
        $targets = @('Physics3DAuthoringAutomationSmoke', 'VfxAuthoringSmoke', 'VfxRuntimeAutomationSmoke') + $targets
    }
    foreach ($target in $targets) {
        InvokeCheck "build-$target" @('-action', 'Build', '-targets', $target)
    }
}
elseif ($mode -eq 'BuildPublic') {
    InvokeCheck 'build-Editor' @('-action', 'Build', '-targets', 'Editor')
    InvokeCheck 'prepare-mcp' @('-action', 'PrepareMcp')
}
elseif ($mode -eq 'BuildDebug') {
    InvokeCheck 'build-debug' @('-action', 'Build')
}
else {
    $cpu_runner = Join-Path $run 'cpu-test.ps1'
    @'
param([string] $config_path)
$ErrorActionPreference = 'Stop'
$config = Get-Content -LiteralPath $config_path -Raw | ConvertFrom-Json
New-Item -ItemType Directory -Path $config.working_directory | Out-Null
Set-Location -LiteralPath $config.working_directory
$test_arguments = @($config.arguments)
& $config.executable @test_arguments
exit $LASTEXITCODE
'@ | Set-Content -LiteralPath $cpu_runner -Encoding utf8
    $cases = @(@('Physics3DSceneSmoke', 'authoring'), @('Physics3DWorldSmoke', ''), @('Physics3DSceneSmoke', 'all'),
               @('Physics3DSerializationSmoke', 'all'), @('Test', '--automation-security-tests'), @('AutomationSessionSmoke', ''))
    if ($mode -eq 'OwnerTests') {
        $cases = @(@('Physics3DAuthoringAutomationSmoke', ''), @('VfxAuthoringSmoke', ''), @('VfxRuntimeAutomationSmoke', '')) + $cases
    }
    foreach ($case in $cases) {
        $name = "$($case[0])-$($case[1])"
        $arguments = if ($case[1]) { @($case[1]) } else { @() }
        if ($case[0] -in @('VfxAuthoringSmoke', 'VfxRuntimeAutomationSmoke')) {
            $arguments = @((Join-Path $run "$($case[0])-fixture"))
        }
        if ($case[0] -eq 'AutomationSessionSmoke') {
            $arguments = @((Join-Path $run 'session-fixture'))
        }
        $config_path = Join-Path $run "$name.json"
        @{ executable = (Join-Path $bin "$($case[0]).exe"); working_directory = (Join-Path $run "$name-work"); arguments = $arguments } |
            ConvertTo-Json -Depth 4 | Set-Content -LiteralPath $config_path -Encoding utf8
        InvokeCheck $name @('-action', 'Invoke', '-resource', 'Cpu', '-command_path', $cpu_runner, '-command_args', $config_path)
    }
}
Write-Output "PASS mode=$mode run=$run"
