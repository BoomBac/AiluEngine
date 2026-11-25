param(
    [Parameter(Mandatory)][string] $Python,
    [Parameter(Mandatory)][ValidateSet('Cpu','Gpu','Desktop')][string] $Resource,
    [Parameter(Mandatory)][string] $Output,
    [Parameter(Mandatory)][string] $Worktree,
    [Parameter(Mandatory)][string] $Binaries,
    [Parameter(Mandatory)][string] $Build,
    [Parameter(Mandatory)][string] $Project,
    [string] $Manifest = (Join-Path $PSScriptRoot 'cases.json'),
    [string[]] $Ids = @(),
    [string[]] $Tags = @(),
    [ValidateRange(1,16)][int] $Jobs = 1,
    [string] $Profile,
    [string[]] $Fragments = @(),
    [switch] $Report,
    [switch] $DryRun
)
$ErrorActionPreference = 'Stop'
# This audited adapter runs INSIDE PeripheralWorkspace Invoke with the SAME resource. The caller holds the resource/task lease.
$task_name = Split-Path $Worktree -Leaf
$task_config_path = Join-Path (Split-Path (Split-Path $Worktree -Parent) -Parent) "tasks/$task_name.json"
$task_config = Get-Content -LiteralPath $task_config_path -Raw | ConvertFrom-Json
foreach ($item in @(@('worktree',$Worktree),@('binaries',$Binaries),@('build',$Build),@('project',$Project))) {
    if ([IO.Path]::GetFullPath($task_config.($item[0])) -ne [IO.Path]::GetFullPath($item[1])) { throw "Task manifest path mismatch: $($item[0])" }
}
$arguments = @('-B', (Join-Path $PSScriptRoot 'platform.py'), 'run', '--manifest', $Manifest, '--output', $Output, '--jobs', "$Jobs",
    '--var', "worktree=$Worktree", '--var', "binaries=$Binaries", '--var', "build=$Build", '--var', "project=$Project")
foreach ($id in $Ids) { $arguments += @('--id', $id) }
foreach ($tag in $Tags) { $arguments += @('--tag', $tag) }
if ($DryRun) { $arguments += '--dry-run' }
if ($Profile) { $arguments += @('--profile', $Profile) }
foreach ($fragment in $Fragments) { $arguments += @('--fragment', $fragment) }
if ($Report) { $arguments += '--report' }
$env:AILU_TEST_PLATFORM_RESOURCE = $Resource
$env:AILU_TEST_PLATFORM_BASELINE = $task_config.baseline
try { & $Python @arguments; exit $LASTEXITCODE }
finally { Remove-Item Env:AILU_TEST_PLATFORM_RESOURCE,Env:AILU_TEST_PLATFORM_BASELINE -ErrorAction SilentlyContinue }
