#requires -Version 7.2
[CmdletBinding()]
param()
$tokens = $null
$parse_errors = $null
$ast = [Management.Automation.Language.Parser]::ParseFile((Join-Path $PSScriptRoot 'PeripheralWorkspace.ps1'), [ref] $tokens, [ref] $parse_errors)
if ($parse_errors.Count) { throw ($parse_errors | Out-String) }
# Load only pure routing helpers; never execute the workspace action dispatcher.
foreach ($name in @('ValidatePlanRelativePath', 'ResolvePlanSettings', 'ResolveTaskReadme')) {
    $function_ast = $ast.Find({ param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name }, $false)
    if (-not $function_ast) { throw "Missing routing helper: $name" }
    . ([scriptblock]::Create($function_ast.Extent.Text))
}
function Assert([bool] $condition, [string] $name) {
    if (-not $condition) { throw "FAIL: $name" }
    Write-Output "PASS: $name"
}
function Reject([scriptblock] $operation, [string] $name) {
    $rejected = $false
    try { & $operation | Out-Null } catch { $rejected = $true }
    Assert $rejected $name
}
$legacy = ResolvePlanSettings 'Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint' @{}
Assert ($legacy.readmes.Count -eq 7) 'Legacy default retains all seven task mappings'
Assert ((ResolveTaskReadme $legacy 's1-extra' 'F:/plan') -eq (Join-Path 'F:/plan' 'S1-test-platform/README.md')) 'Legacy task prefix retains README routing'
$native = ResolvePlanSettings 'Doc/exec-plans/active/AiluEngine_AI_Native_Gameplay_ExecPlan' @{
    'native-physics' = 'S1-physics/README.md'; 'native-animation' = 'S2-animation/README.md'; 'native-ui' = 'S3-ui/README.md'
}
foreach ($task in @('native-physics', 'native-animation', 'native-ui')) {
    Assert ((ResolveTaskReadme $native $task 'F:/plan') -eq (Join-Path 'F:/plan' $native.readmes[$task])) "Exact native task route: $task"
}
Assert ((ResolveTaskReadme $native 's1' 'F:/plan') -eq 'Environment validation only; no implementation is assigned') 'Custom plans do not inherit old task permissions'
$restored = ($native | ConvertTo-Json -Depth 5 | ConvertFrom-Json -AsHashtable)
Assert ((ResolveTaskReadme $restored 'native-ui' 'F:/plan') -eq (Join-Path 'F:/plan' 'S3-ui/README.md')) 'Suite JSON round-trip retains task mapping'
foreach ($bad in @('../outside', 'Doc/../outside', 'C:/outside', '//server/share', 'Doc\..\outside', '', 'Doc:stream', '/rooted', 'Doc/.. /outside', 'Doc./outside')) {
    Reject { ResolvePlanSettings $bad @{} } "Reject unsafe plan path: $bad"
}
Reject { ResolvePlanSettings 'Doc/plan' @{ 'native-ui' = '../outside' } } 'Reject task README traversal'
Reject { ResolvePlanSettings 'Doc/plan' @{ '../task' = 'README.md' } } 'Reject invalid task map key'
