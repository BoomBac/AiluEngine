#requires -Version 7.2
[CmdletBinding()]
param([Parameter(Mandatory)][string] $project_root, [Parameter(Mandatory)][string] $editor_executable,
    [Parameter(Mandatory)][ValidateSet('editor.get_state','editor.chrome','editor.theme','render.capture_window','render.capture_status',
        'scene.query_entities','scene.create_entity','editor.undo')][string] $method,
    [string] $arguments_json = '{}', [Parameter(Mandatory)][string] $evidence_path)
$ErrorActionPreference = 'Stop'
$project_root = [IO.Path]::GetFullPath($project_root).TrimEnd('\','/')
if (-not $project_root.StartsWith('F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-wave2-b1fc386c\s6\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Only the S6 private project is accepted'
}
if (-not [IO.Path]::GetFullPath($evidence_path).StartsWith('F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\ai-peripheral-wave2-b1fc386c\s6\',
    [StringComparison]::OrdinalIgnoreCase)) { throw 'Only S6 evidence output is accepted' }
if (Test-Path -LiteralPath $evidence_path) { throw 'Choose a fresh per-call evidence path' }
$session = Get-Content -Raw -LiteralPath (Join-Path $project_root '.ailu/editor_session.json') | ConvertFrom-Json
if ([IO.Path]::GetFullPath($session.project_path).TrimEnd('\','/') -ne $project_root) { throw 'Session project mismatch' }
$editor_process = Get-Process -Id $session.pid -ErrorAction Stop
if ([IO.Path]::GetFullPath($editor_process.Path) -ne [IO.Path]::GetFullPath($editor_executable)) { throw 'Session executable/PID mismatch' }
$pipe_name = [IO.Path]::GetFileName($session.pipe_name)
if ($pipe_name -ne $session.session_id -or $pipe_name -notmatch '^ailu_editor_[a-fA-F0-9-]+$') { throw 'Invalid private pipe/session identity' }
$request = @{ request_id = [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds(); method = $method;
    arguments = ($arguments_json | ConvertFrom-Json -AsHashtable);
    context = @{ caller = 'S6ReleaseAcceptance' } }
$timeout = [Threading.CancellationTokenSource]::new(30000)
$pipe = [IO.Pipes.NamedPipeClientStream]::new('.', $pipe_name, [IO.Pipes.PipeDirection]::InOut, [IO.Pipes.PipeOptions]::Asynchronous)
$record = @{ schema=1; pid=$editor_process.Id; executable=$editor_process.Path; project=$project_root; session_id=$session.session_id;
    pid_start_utc=$editor_process.StartTime.ToUniversalTime().ToString('o'); request=$request; utc=[DateTime]::UtcNow.ToString('o') }
function ReadBytes([int] $count) {
    $buffer = [byte[]]::new($count)
    $offset = 0
    while ($offset -lt $count) {
        $read = $pipe.ReadAsync($buffer, $offset, $count-$offset, $timeout.Token).GetAwaiter().GetResult()
        if ($read -eq 0) { throw 'Private Editor pipe disconnected' }
        $offset += $read
    }
    return ,$buffer
}
try {
    $pipe.ConnectAsync(5000, $timeout.Token).GetAwaiter().GetResult()
    $data = [Text.Encoding]::UTF8.GetBytes(($request | ConvertTo-Json -Depth 20 -Compress))
    $prefix = [BitConverter]::GetBytes([uint32]$data.Length)
    $pipe.WriteAsync($prefix,0,4,$timeout.Token).GetAwaiter().GetResult()
    $pipe.WriteAsync($data,0,$data.Length,$timeout.Token).GetAwaiter().GetResult()
    $length = [BitConverter]::ToUInt32((ReadBytes 4),0)
    if ($length -gt 4194304) { throw 'Unexpectedly large Editor response' }
    $response = [Text.Encoding]::UTF8.GetString((ReadBytes $length)) | ConvertFrom-Json -AsHashtable
    $record.response = $response
    if (-not $response.success) { throw ($response | ConvertTo-Json -Depth 12 -Compress) }
    $response.data | ConvertTo-Json -Depth 30
}
catch { $record.error = $_.Exception.Message; throw }
finally {
    $pipe.Dispose(); $timeout.Dispose()
    $null = New-Item -ItemType Directory -Path (Split-Path $evidence_path -Parent) -Force
    $record | ConvertTo-Json -Depth 40 | Set-Content -LiteralPath $evidence_path -Encoding utf8
}