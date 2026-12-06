param(
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$McpDll,
    [Parameter(Mandatory = $true)][string]$Output,
    [ValidateSet('author', 'reopen', 'read_only')][string]$Mode = 'author',
    [string]$Identity,
    [switch]$Capture,
    [double]$DerivedTimeout = 60
)

# Attach only: the milestone owner launches/closes the exact isolated native Editor and records its binary identity.
# A fresh Editor with host read_only grants is required for Mode=read_only; caller-supplied JSON cannot grant permissions.
$ErrorActionPreference = 'Stop'
$project_path = (Resolve-Path -LiteralPath $Project).Path
if (Test-Path -LiteralPath $project_path -PathType Leaf) {
    $project_path = Split-Path -Parent $project_path
}
$mcp_path = (Resolve-Path -LiteralPath $McpDll).Path
$session_path = Join-Path $project_path '.ailu/editor_session.json'
if (-not (Test-Path -LiteralPath $session_path -PathType Leaf)) {
    throw 'No Editor session for this project; launch the owned isolated Editor before this attach-only runner.'
}
$driver_args = @((Join-Path $PSScriptRoot 'TerrainM4McpValidation.py'), '--project', $project_path, '--mcp-dll', $mcp_path,
    '--output', $Output, '--mode', $Mode, '--derived-timeout', [string]$DerivedTimeout)
if ($Identity) {
    $driver_args += @('--identity', (Resolve-Path -LiteralPath $Identity).Path)
}
if ($Capture) {
    $driver_args += '--capture'
}
& python @driver_args
if ($LASTEXITCODE -ne 0) {
    throw "Terrain M4 MCP validation failed with exit code $LASTEXITCODE; preserve the fresh output's transcript and result.json."
}