#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $mcp_path,
    [Parameter(Mandatory)][string] $output_dir
)
$ErrorActionPreference = 'Stop'
$mcp_path = (Resolve-Path -LiteralPath $mcp_path).Path
$output_dir = [IO.Path]::GetFullPath($output_dir)
if (-not $output_dir.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase) -or
    (Test-Path -LiteralPath $output_dir)) {
    throw 'Expected a fresh output directory below F:\AiluEngine\TestArtifacts'
}
$ancestor = Get-Item -LiteralPath (Split-Path $output_dir -Parent)
while ($null -ne $ancestor) {
    if ($ancestor.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw 'The test output directory must not traverse a reparse point'
    }
    $ancestor = $ancestor.Parent
}
$null = [IO.Directory]::CreateDirectory($output_dir)
$checks = [Collections.Generic.List[object]]::new()
$receipt = @{ status = 'FAIL'; checks = $checks; mcp_path = $mcp_path; mcp_sha256 = (Get-FileHash -LiteralPath $mcp_path).Hash;
    scope = 'Error conversion and local failures only; no Editor or IPC transport acceptance' }
function Check([bool] $condition, [string] $name) {
    $checks.Add(@{ name = $name; passed = $condition })
    if (-not $condition) {
        throw "Failed: $name"
    }
}
function InspectJson($node) {
    return $node.ToJsonString() | ConvertFrom-Json -AsHashtable -Depth 60
}
function InvokeToolCall($server, $parameters) {
    $invoke_args = [object[]]::new(1)
    $invoke_args[0] = $parameters
    return ,($script:handle_call.Invoke($server, $invoke_args))
}
try {
    $assembly = [Reflection.Assembly]::LoadFrom($mcp_path)
    $server_type = $assembly.GetType('AiluMcp.McpServer', $true)
    $script:handle_call = $server_type.GetMethod('HandleToolsCall', [Reflection.BindingFlags] 'NonPublic,Instance')
    $tool_error = $server_type.GetMethod('ToolError', [Reflection.BindingFlags] 'NonPublic,Static')
    $parameters = [Text.Json.Nodes.JsonNode]::Parse('{"name":"editor.apply_transaction","arguments":{"operations":[]}}').AsObject()
    $native_response = [Text.Json.Nodes.JsonNode]::Parse((@(
        '{"success":false,"request_id":1,"error":{"code":"invalid_argument","message":"final validation failed","details":{'
        '"state_restored":false,"diagnostics":[{"code":"invalid_mass","entity_guid":"test-entity","range":[0.001,1000]}],'
        '"rollback_failures":[{"operation_index":2,"operation":"scene.set_property","code":"invalid_argument",'
        '"message":"old mass rejected","details":{"property_path":"_mass","value":-1}}],'
        '"undone_operation_indices":[3,0]},"future_field":{"retained":true}}}'
    ) -join '')).AsObject()
    $original_json = $native_response.ToJsonString()
    $formatted = $tool_error.Invoke($null, [object[]] @('invalid_argument', 'final validation failed', [long] 1, $native_response['error']))
    $parsed = InspectJson $formatted
    Check ($parsed.isError -eq $true -and $parsed.content.Count -eq 1 -and $parsed.content[0].type -eq 'text') 'Legacy error envelope is unchanged'
    Check ($parsed.content[0].text -ceq 'invalid_argument: final validation failed (request_id=1)') 'Legacy error text is byte-for-byte compatible'
    Check ($parsed.structuredContent.request_id -eq 1 -and $parsed.structuredContent.error.message -ceq 'final validation failed') 'Structured message is raw'
    Check ([Text.Json.Nodes.JsonNode]::DeepEquals($native_response['error'], $formatted['structuredContent']['error'])) 'All native error fields survive'
    $formatted['structuredContent']['error']['details']['rollback_failures'][0]['details']['value'] = [Text.Json.Nodes.JsonNode]::Parse('100')
    Check ($native_response.ToJsonString() -ceq $original_json) 'Mutating returned nested details does not mutate the pipe response'
    Check ([object]::ReferenceEquals($native_response['error'].Parent, $native_response)) 'Original error retains its source parent'

    $without_request_id = $tool_error.Invoke($null, [object[]] @('invalid_argument', 'final validation failed', [long] 0, $native_response['error']))
    $without_id_json = InspectJson $without_request_id
    Check ($without_id_json.content[0].text -ceq 'invalid_argument: final validation failed') 'Zero request id keeps legacy text without suffix'
    Check ($without_id_json.structuredContent.request_id -eq 0) 'Zero request id remains explicit in structured output'

    $disconnected = [Activator]::CreateInstance($server_type, [object[]] @($null))
    $no_editor = InspectJson (InvokeToolCall $disconnected $parameters)
    $expected_message = 'The Ailu editor is not reachable. Start the editor with a project open and retry.'
    Check ($no_editor.content[0].text -ceq ('editor_not_connected: ' + $expected_message)) 'Disconnected error retains existing text'
    $local_error_matches = $no_editor.structuredContent.error.code -ceq 'editor_not_connected' -and $no_editor.structuredContent.request_id -eq 0
    Check $local_error_matches 'Local error has structured code'
    Check (-not $no_editor.structuredContent.error.ContainsKey('details')) 'Local errors do not invent native diagnostics'
    $transport_result = $tool_error.Invoke($null, [object[]] @('transport_error', 'Lost connection to the Ailu editor.', [long] 0, $null))
    $transport_error = InspectJson $transport_result
    Check ($transport_error.content[0].text -ceq 'transport_error: Lost connection to the Ailu editor.') 'Transport formatter retains existing text'
    $transport_code_matches = $transport_error.structuredContent.error.code -ceq 'transport_error' -and $transport_error.isError -eq $true
    Check $transport_code_matches 'Transport formatter has structured code'
    $receipt.status = 'PASS'
}
catch {
    $receipt.error = $_.ToString()
    throw
}
finally {
    $receipt.check_count = $checks.Count
    $receipt | ConvertTo-Json -Depth 60 | Set-Content -LiteralPath (Join-Path $output_dir 'report.json') -Encoding utf8
}
Write-Output ("MCP error response checks: PASS ({0})" -f $checks.Count)
