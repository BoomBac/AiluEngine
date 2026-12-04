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
$receipt = @{ status = 'FAIL'; checks = $checks; mcp_path = $mcp_path; mcp_sha256 = (Get-FileHash -LiteralPath $mcp_path).Hash }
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
    return ,($script:handle_call.Invoke($server, [object[]] @($parameters)))
}
try {
    $assembly = [Reflection.Assembly]::LoadFrom($mcp_path)
    $server_type = $assembly.GetType('AiluMcp.McpServer', $true)
    $connection_type = $assembly.GetType('AiluMcp.EditorConnection', $true)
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

    # Exercise real tool dispatch and framing on a private protocol fixture, without an Editor session.
    $pipe_name = 'ailu-mcp-errors-' + [Guid]::NewGuid().ToString('N')
    $pipe = [IO.Pipes.NamedPipeServerStream]::new($pipe_name, [IO.Pipes.PipeDirection]::InOut, 1,
        [IO.Pipes.PipeTransmissionMode]::Byte, [IO.Pipes.PipeOptions]::Asynchronous)
    $connection = [Activator]::CreateInstance($connection_type, [object[]] @($pipe_name))
    try {
        $connected = $pipe.WaitForConnectionAsync()
        Check ($connection.Connect(5000)) 'Private named pipe connects'
        Check ($connected.Wait(5000)) 'Private server accepts the connection'
        $server = [Activator]::CreateInstance($server_type, [object[]] @($connection))
        $payload = [Text.Encoding]::UTF8.GetBytes($original_json)
        $frame = [byte[]] ([BitConverter]::GetBytes([uint32] $payload.Length) + $payload)
        $pending_write = $pipe.WriteAsync($frame, 0, $frame.Length)
        $actual = InvokeToolCall $server $parameters
        Check ($pending_write.Wait(5000)) 'Native response frame was delivered'
        $actual_json = InspectJson $actual
        Check ($actual_json.isError -eq $true -and $actual_json.content[0].text -ceq $parsed.content[0].text) 'Tool dispatch keeps native error text'
        Check ([Text.Json.Nodes.JsonNode]::DeepEquals($native_response['error'], $actual['structuredContent']['error'])) 'Tool dispatch forwards complete error'
        Check ($actual_json.structuredContent.request_id -eq 1) 'Tool dispatch forwards request id'
        $length_bytes = [byte[]]::new(4)
        $pipe.ReadExactly($length_bytes, 0, 4)
        $request_bytes = [byte[]]::new([BitConverter]::ToUInt32($length_bytes, 0))
        $pipe.ReadExactly($request_bytes, 0, $request_bytes.Length)
        $request = [Text.Encoding]::UTF8.GetString($request_bytes) | ConvertFrom-Json -AsHashtable
        Check ($request.method -ceq 'editor.apply_transaction' -and $request.request_id -eq 1) 'Fixture used the real request path'
        Check ($request.context.caller -ceq 'mcp' -and -not $request.context.ContainsKey('permissions')) 'Request permission boundary is unchanged'
        Check ([object]::ReferenceEquals($parameters['arguments'].Parent, $parameters)) 'Input arguments remain owned by the input request'
    }
    finally {
        $connection.Dispose()
        $pipe.Dispose()
    }

    $disconnected = [Activator]::CreateInstance($server_type, [object[]] @($null))
    $no_editor = InspectJson (InvokeToolCall $disconnected $parameters)
    $expected_message = 'The Ailu editor is not reachable. Start the editor with a project open and retry.'
    Check ($no_editor.content[0].text -ceq ('editor_not_connected: ' + $expected_message)) 'Disconnected error retains existing text'
    $local_error_matches = $no_editor.structuredContent.error.code -ceq 'editor_not_connected' -and $no_editor.structuredContent.request_id -eq 0
    Check $local_error_matches 'Local error has structured code'
    Check (-not $no_editor.structuredContent.error.ContainsKey('details')) 'Local errors do not invent native diagnostics'
    $disposed_connection = [Activator]::CreateInstance($connection_type, [object[]] @($pipe_name))
    $disposed_connection.Dispose()
    $broken_server = [Activator]::CreateInstance($server_type, [object[]] @($disposed_connection))
    $transport_error = InspectJson (InvokeToolCall $broken_server $parameters)
    Check ($transport_error.content[0].text -ceq 'transport_error: Lost connection to the Ailu editor.') 'Transport error retains existing text'
    Check ($transport_error.structuredContent.error.code -ceq 'transport_error' -and $transport_error.isError -eq $true) 'Transport error has structured code'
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
