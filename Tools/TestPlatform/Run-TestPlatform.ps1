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
    [switch] $DryRun
)
$ErrorActionPreference = 'Stop'
# This audited adapter runs INSIDE PeripheralWorkspace Invoke. That caller owns the task and GPU/Desktop lease.
$env:AILU_TEST_PLATFORM_RESOURCE = $Resource
$arguments = @('-B', (Join-Path $PSScriptRoot 'platform.py'), 'run', '--manifest', $Manifest, '--output', $Output, '--jobs', "$Jobs",
    '--var', "worktree=$Worktree", '--var', "binaries=$Binaries", '--var', "build=$Build", '--var', "project=$Project")
foreach ($id in $Ids) { $arguments += @('--id', $id) }
foreach ($tag in $Tags) { $arguments += @('--tag', $tag) }
if ($DryRun) { $arguments += '--dry-run' }
try { & $Python @arguments; exit $LASTEXITCODE }
finally { Remove-Item Env:AILU_TEST_PLATFORM_RESOURCE -ErrorAction SilentlyContinue }
