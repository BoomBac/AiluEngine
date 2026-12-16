param(
    [string]$ToolPath = (Join-Path $PSScriptRoot '../../AiluHeadTool/bin/x64/debug/AiluHeadTool.exe')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$task_root = [IO.Path]::GetFullPath('F:\AiluEngine\TestArtifacts\cpp-build-dependency-round5-20261215')
$run_name = 'aht-access-{0}-{1}' -f ([DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ')), ([Guid]::NewGuid().ToString('N').Substring(0, 8))
$run_dir = [IO.Path]::GetFullPath((Join-Path $task_root $run_name))
if (-not $run_dir.StartsWith($task_root + [IO.Path]::DirectorySeparatorChar, [StringComparison]::OrdinalIgnoreCase))
{
    throw 'The regression output must remain inside the task artifact directory.'
}
$tool_path = (Resolve-Path -LiteralPath $ToolPath).Path
$project_dir = Join-Path $run_dir 'project'
$tool_dir = Join-Path $project_dir 'AiluHeadTool/bin/x64/debug'
$config_dir = Join-Path $tool_dir 'AHT'
$fixture_dir = Join-Path $project_dir 'Engine/Inc'
New-Item -ItemType Directory -Path $config_dir, $fixture_dir, (Join-Path $project_dir '.ailu/lua') -Force | Out-Null
Copy-Item -LiteralPath $tool_path -Destination (Join-Path $tool_dir 'AiluHeadTool.exe')
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'AccessScopeFixture.h') -Destination $fixture_dir
Set-Content -LiteralPath (Join-Path $config_dir 'aht.ini') -Value "[HeadDir]`nEngine/Inc`n`n[FilteredBaseClasses]" -Encoding utf8NoBOM
New-Item -ItemType File -Path (Join-Path $config_dir 'cache.txt'), (Join-Path $config_dir 'class_ns_map.txt') | Out-Null

$previous_location = Get-Location
try
{
    Set-Location -LiteralPath $tool_dir
    & (Join-Path $tool_dir 'AiluHeadTool.exe') 2>&1 | Tee-Object -FilePath (Join-Path $run_dir 'generation.log')
    if ($LASTEXITCODE -ne 0)
    {
        throw "AiluHeadTool failed with exit code $LASTEXITCODE."
    }
}
finally
{
    Set-Location -LiteralPath $previous_location.Path
}

$contract = (Get-Content -LiteralPath (Join-Path $config_dir 'generated-output-version.txt') -Raw).Trim()
if ($contract -ne 'script-binding-complete-types-v4-reflection-access-v5')
{
    throw "The copied tool does not contain the access-scope fix: $contract"
}
$generated_cpp = Get-Content -LiteralPath (Join-Path $fixture_dir 'generated/AccessScopeFixture.gen.cpp') -Raw
$expected = [ordered]@{
    AccessDefaultStruct = [ordered]@{ _default_struct = $true }
    AccessExplicitClass = [ordered]@{
        _default_class = $false; _explicit_public = $true; _explicit_private = $false; _explicit_protected = $false; _public_tail = $true
    }
    AccessAfterPublicClass = [ordered]@{ _class_after_public = $false; _private_tail = $false }
    AccessAfterPrivateStruct = [ordered]@{
        _struct_after_private = $true; _struct_explicit_private = $false; _struct_explicit_protected = $false; _struct_explicit_public = $true
    }
    AccessNestedClass = [ordered]@{
        _public_after_private_nested = $true; _private_after_public_nested = $false; _private_after_forward = $false
        _private_after_literals = $false; _private_after_template = $false; _private_after_enum = $false; _public_after_reflected_enum = $true
    }
}
$observed = [ordered]@{}
foreach ($type_entry in $expected.GetEnumerator())
{
    $type_name = [regex]::Escape($type_entry.Key)
    $type_block = [regex]::Match($generated_cpp,
        "(?s)const Ailu::Type\* Ailu::Z_Construct_${type_name}_Type\(\).*?(?=const Ailu::Type\* Ailu::${type_name}::GetPrivateStaticClass\()")
    if (-not $type_block.Success)
    {
        throw "The fixture did not generate the expected type $($type_entry.Key)."
    }
    $actual_members = [ordered]@{}
    foreach ($member in [regex]::Matches($type_block.Value, 'builder(\w+)\._is_public = (true|false);'))
    {
        $actual_members[$member.Groups[1].Value] = $member.Groups[2].Value -eq 'true'
    }
    if ($actual_members.Count -ne $type_entry.Value.Count)
    {
        throw "Unexpected reflected member count for $($type_entry.Key): $($actual_members.Count)."
    }
    foreach ($member_entry in $type_entry.Value.GetEnumerator())
    {
        if (-not $actual_members.Contains($member_entry.Key) -or $actual_members[$member_entry.Key] -ne $member_entry.Value)
        {
            throw "Wrong visibility for $($type_entry.Key)::$($member_entry.Key); expected $($member_entry.Value)."
        }
    }
    $observed[$type_entry.Key] = $actual_members
}
if ([regex]::Matches($generated_cpp, 'const Ailu::Type\* Ailu::Z_Construct_\w+_Type\(\)').Count -ne $expected.Count)
{
    throw 'Unexpected or missing reflected type registrations.'
}
$result = [ordered]@{
    status = 'Passed'; contract = $contract; type_count = $expected.Count
    member_count = ($expected.Values | ForEach-Object { $_.Count } | Measure-Object -Sum).Sum
    observed = $observed; generated_cpp = (Join-Path $fixture_dir 'generated/AccessScopeFixture.gen.cpp')
    scope = 'Isolated AHT generation and metadata inspection; no Engine/Editor compilation or execution.'
}
$result | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $run_dir 'result.json') -Encoding utf8NoBOM
Write-Output "Passed access-scope generation regression: $($result.type_count) types, $($result.member_count) fields; $run_dir"
