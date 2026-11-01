param([string]$RepositoryRoot = (Split-Path $PSScriptRoot -Parent))
$ErrorActionPreference = 'Stop'
$header = [IO.File]::ReadAllText((Join-Path $RepositoryRoot 'Engine\Inc\Render\GfxCommand.h'))
$source = [IO.File]::ReadAllText((Join-Path $RepositoryRoot 'Engine\Src\Render\GfxCommand.cpp'))
$enum_match = [regex]::Match($header, 'enum class EGpuCommandType[^\{]*\{([^}]*)\}')
if (-not $enum_match.Success) { throw 'GPU command enum was not found' }
$enum_values = @([regex]::Matches($enum_match.Groups[1].Value, '\bk[A-Za-z0-9_]+\b') | ForEach-Object Value | Where-Object { $_ -ne 'kCount' })
$types = @{}
foreach ($type_match in [regex]::Matches($header, 'struct (\w+) : public TypedGfxCommand<EGpuCommandType::(\w+)>')) {
    $types[$type_match.Groups[2].Value] = $type_match.Groups[1].Value
}
$name_begin = $source.IndexOf('const char *GfxCommandTypeName(')
$destroy_begin = $source.IndexOf('void DestroyCommand(')
$pool_begin = $source.IndexOf('static CommandPool *')
if ($name_begin -lt 0 -or $destroy_begin -lt 0 -or $pool_begin -lt 0) { throw 'GPU command function boundaries were not found' }
$name_source = $source.Substring($name_begin, $destroy_begin - $name_begin)
$destroy_source = $source.Substring($destroy_begin, $pool_begin - $destroy_begin)
$rows = foreach ($enum_value in $enum_values) {
    $type_name = $types[$enum_value]
    if (-not $type_name) { throw "No concrete packet type for $enum_value" }
    $name_pattern = 'case EGpuCommandType::' + $enum_value + ':\s*return "' + $enum_value + '";'
    $destroy_pattern = 'case EGpuCommandType::' + $enum_value + ':\s*static_cast<' + $type_name + '\s*\*>\(cmd\)->~' + $type_name + '\(\);\s*break;'
    if (-not [regex]::IsMatch($name_source, $name_pattern)) { throw "Missing/exact-name mismatch for $enum_value" }
    if (-not [regex]::IsMatch($destroy_source, $destroy_pattern)) { throw "Missing/concrete-destructor mismatch for $enum_value ($type_name)" }
    [pscustomobject]@{ enum = $enum_value; concrete_type = $type_name; name = 'PASS'; destroy = 'PASS' }
}
if ($types.Count -ne $enum_values.Count) { throw 'Concrete packet type count differs from enum count' }
if ($header.Contains('SafeResetCommand') -or [regex]::IsMatch($header, 'void Reset\(\)')) { throw 'Packet-level Reset reintroduced; audit construction/destruction contract' }
[pscustomobject]@{ result = 'PASS'; command_type_count = $enum_values.Count; types = @($rows) } | ConvertTo-Json -Depth 4
