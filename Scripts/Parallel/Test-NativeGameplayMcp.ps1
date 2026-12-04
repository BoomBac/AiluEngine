#requires -Version 7.2
[CmdletBinding()]
param([Parameter(Mandatory)][string] $manifest_path, [switch] $baseline_smoke)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'Peripheral.Common.ps1')
$manifest_path = FullPath $manifest_path
if ($manifest_path -notmatch '^F:\\AiluEngine\\Parallel\\[a-z0-9-]+\\tasks\\(native-physics|native-animation|native-ui)[.]json$') {
    throw 'Expected an AI Native Gameplay task manifest under F:\AiluEngine\Parallel'
}
$suite = ReadSuite (Split-Path (Split-Path $manifest_path -Parent) -Parent)
$manifest = ReadTask $suite ([IO.Path]::GetFileNameWithoutExtension($manifest_path))
$null = CheckTask $suite $manifest
if ($baseline_smoke -and $manifest.task -ne 'native-physics') {
    throw 'The shared baseline smoke runs only in native-physics'
}
# Invoke -resource Desktop owns the desktop/GPU and task locks around this runner.
if ([IO.Path]::GetFullPath($env:TEMP) -ne (Join-Path $manifest.tests 'temp')) {
    throw 'Run this script through PeripheralWorkspace Invoke with resource Desktop'
}
$session_path = Join-Path $manifest.project '.ailu\editor_session.json'
if (Test-Path -LiteralPath $session_path) {
    throw 'An existing session must be reviewed by the coordinator; it will not be overwritten or deleted'
}
$editor_path = Join-Path $manifest.binaries 'out\editor\bin\x64\debug\Editor.exe'
$mcp_path = Join-Path $manifest.binaries 'mcp\AiluMcpServer.dll'
foreach ($path in @($editor_path, $mcp_path)) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Missing private binary: $path"
    }
}
$report_root = Join-Path $manifest.tests ('reports\s0-mcp\run-' + [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssffff'))
NewDirectory $report_root
$script:request_id = 0
$script:mcp = $null
$editor = $null
$editor_stdout = $null
$editor_stderr = $null
$mcp_stderr = $null
$run_active = $false
$receipt = @{ result = 'FAIL'; task = $manifest.task; baseline = $manifest.baseline; baseline_smoke = [bool] $baseline_smoke;
    report_root = $report_root; project = $manifest.project; editor = $editor_path; mcp = $mcp_path; cleanup = @{ editor_forced = $false; mcp_forced = $false } }

function RequestOwnedWindowClose([int] $process_id) {
    if (-not ('NativeGameplayWindowClose' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class NativeGameplayWindowClose
{
    private delegate bool WindowEnumerator(IntPtr window, IntPtr argument);
    [DllImport("user32.dll")]
    private static extern bool EnumWindows(WindowEnumerator callback, IntPtr argument);
    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr window, out uint process_id);
    [DllImport("user32.dll", SetLastError = true)]
    private static extern bool PostMessageW(IntPtr window, uint message, IntPtr wparam, IntPtr lparam);
    public static int RequestClose(int process_id)
    {
        int posted = 0;
        EnumWindows((window, argument) =>
        {
            uint owner;
            GetWindowThreadProcessId(window, out owner);
            if (owner == (uint)process_id && PostMessageW(window, 0x0010, IntPtr.Zero, IntPtr.Zero))
            {
                ++posted;
            }
            return true;
        }, IntPtr.Zero);
        return posted;
    }
}
'@
    }
    return [NativeGameplayWindowClose]::RequestClose($process_id)
}

function StartPrivateProcess([string] $file, [string[]] $arguments, [bool] $stdio) {
    $start_info = [Diagnostics.ProcessStartInfo]::new($file)
    $start_info.UseShellExecute = $false
    $start_info.CreateNoWindow = $true
    $start_info.WindowStyle = 'Hidden'
    $start_info.WorkingDirectory = $manifest.runtime
    $start_info.RedirectStandardOutput = $true
    $start_info.RedirectStandardError = $true
    $start_info.RedirectStandardInput = $stdio
    foreach ($argument in $arguments) {
        $start_info.ArgumentList.Add($argument)
    }
    return [Diagnostics.Process]::Start($start_info)
}

function Request([string] $method, [hashtable] $parameters = @{}) {
    $script:request_id++
    $request = @{ jsonrpc = '2.0'; id = $script:request_id; method = $method; params = $parameters }
    $mcp.StandardInput.WriteLine(($request | ConvertTo-Json -Depth 30 -Compress))
    $mcp.StandardInput.Flush()
    $pending = $mcp.StandardOutput.ReadLineAsync()
    if (-not $pending.Wait(30000)) {
        throw "Timed out waiting for MCP response: $method"
    }
    $line = $pending.GetAwaiter().GetResult()
    if ([string]::IsNullOrWhiteSpace($line)) {
        throw "MCP closed stdout while awaiting: $method"
    }
    $response = $line | ConvertFrom-Json -AsHashtable -Depth 60
    $name = '{0:D3}-{1}.json' -f $script:request_id, $method.Replace('/', '_')
    WriteJson (Join-Path $report_root $name) @{ request = $request; response = $response }
    if ($response.id -ne $script:request_id -or $response.ContainsKey('error')) {
        throw "MCP RPC failure: $line"
    }
    return $response.result
}

function Call([string] $name, [hashtable] $arguments = @{}) {
    $result = Request 'tools/call' @{ name = $name; arguments = $arguments }
    if ($result.isError) {
        throw "Automation call failed: $name / $($result | ConvertTo-Json -Depth 15 -Compress)"
    }
    $blocks = @($result.content | Where-Object { $_.type -eq 'text' })
    if ($blocks.Count -ne 1) {
        throw "Expected one text result from $name"
    }
    return $blocks[0].text | ConvertFrom-Json -AsHashtable -Depth 60
}

try {
    $editor_arguments = @((Join-Path $manifest.project 'Peripheral.ailuproject'), '--editor-user-dir', $manifest.runtime, '--dock-layout', (Join-Path $manifest.runtime 'dock_layout.json'))
    if ($baseline_smoke) {
        $editor_arguments += '--automation-grant=all'
    }
    $editor = StartPrivateProcess $editor_path $editor_arguments $false
    $receipt.editor_pid = $editor.Id
    $editor_stdout = $editor.StandardOutput.ReadToEndAsync()
    $editor_stderr = $editor.StandardError.ReadToEndAsync()
    $startup_deadline = [DateTime]::UtcNow.AddSeconds(180)
    while (-not (Test-Path -LiteralPath $session_path)) {
        if ($editor.HasExited) {
            throw "Private Editor exited during startup with code $($editor.ExitCode)"
        }
        if ([DateTime]::UtcNow -gt $startup_deadline) {
            throw 'Private Editor session startup timed out'
        }
        Start-Sleep -Milliseconds 200
    }
    $session = ReadJson $session_path
    if ($session.pid -ne $editor.Id -or (FullPath $session.project_path) -ne $manifest.project -or
        $session.pipe_name -notmatch '^\\\\[.]\\pipe\\ailu_editor_' -or [string]::IsNullOrWhiteSpace($session.session_id)) {
        throw 'Session PID/project/pipe identity does not match the Editor owned by this runner'
    }
    $null = CheckTask $suite $manifest
    WriteJson (Join-Path $report_root 'session.json') $session
    WriteJson (Join-Path $report_root 'project.json') (ReadJson (Join-Path $manifest.project 'Peripheral.ailuproject'))
    $receipt.session_id = $session.session_id
    $receipt.pipe_name = $session.pipe_name
    $script:mcp = StartPrivateProcess (ResolveApplication 'dotnet') @($mcp_path, '--project', $manifest.project) $true
    $receipt.mcp_pid = $mcp.Id
    $mcp_stderr = $mcp.StandardError.ReadToEndAsync()
    $initialized = Request 'initialize' @{ protocolVersion = '2024-11-05'; capabilities = @{}; clientInfo = @{ name = 's0-isolation-smoke'; version = '1' } }
    if ($initialized.serverInfo.name -ne 'ailu-mcp') {
        throw 'Unexpected MCP server identity'
    }
    $mcp.StandardInput.WriteLine('{"jsonrpc":"2.0","method":"notifications/initialized"}')
    $tools_result = Request 'tools/list'
    $tool_names = @($tools_result.tools | ForEach-Object { $_.name })
    foreach ($required in @('automation.list_methods', 'editor.get_state', 'gameplay.status', 'gameplay.snapshot')) {
        if ($required -notin $tool_names) {
            throw "Required actual MCP tool missing: $required"
        }
    }
    $methods = Call 'automation.list_methods'
    if ($methods.methods.Count -eq 0 -or -not $methods.ContainsKey('schema_version')) {
        throw 'Automation introspection returned no methods or schema version'
    }
    WriteJson (Join-Path $report_root 'methods-and-schemas.json') $methods
    $receipt.schema_version = $methods.schema_version
    $receipt.tool_count = $tool_names.Count
    $state = Call 'editor.get_state'
    if ((FullPath $state.project_path) -ne $manifest.project) {
        throw 'Read-only editor.get_state returned a different project'
    }
    $receipt.scene_guid = $state.scene_guid
    $null = Call 'gameplay.status'
    if ($baseline_smoke) {
        $probe_id = [guid]::NewGuid().ToString('N')
        $widget_uri = 'project://S0Widget-' + $probe_id + '.alasset'
        $created_asset = Call 'asset.create' @{ kind = 'widget'; asset_path = $widget_uri }
        $asset_before = Call 'asset.inspect' @{ asset_path = $widget_uri }
        if ($asset_before.asset_guid -ne $created_asset.asset_guid -or $asset_before.type -ne 'Ailu.WidgetAsset' -or
            -not $asset_before.ContainsKey('revision')) {
            throw 'Widget inspect did not preserve the created GUID, native type and revision'
        }
        $saved = Call 'asset.save' @{ asset_guid = $asset_before.asset_guid; expected_revision = $asset_before.revision }
        $asset_after = Call 'asset.inspect' @{ asset_path = $widget_uri }
        if (-not $saved.saved -or $asset_after.asset_guid -ne $asset_before.asset_guid -or
            $asset_after.type -ne $asset_before.type -or $asset_after.revision -ne $saved.revision) {
            throw 'Widget save/inspect did not preserve its identity, type and acknowledged editing revision'
        }
        $unknown_uri = 'project://S0UnsupportedAnimation-' + $probe_id + '.alasset'
        $unsupported = Request 'tools/call' @{ name = 'asset.create'; arguments = @{ kind = 'animation_clip'; asset_path = $unknown_uri } }
        if (-not $unsupported.isError -or $unsupported.content[0].text -notlike 'invalid_argument:*' -or
            (Test-Path -LiteralPath (Join-Path $manifest.project ('Assets\S0UnsupportedAnimation-' + $probe_id + '.alasset')))) {
            throw 'Unsupported animation kind was not rejected without creating an asset'
        }
        $receipt.asset = @{ created = $created_asset; before = $asset_before; saved = $saved; after = $asset_after;
            unsupported_animation = $unsupported }
        $entity_name = 'S0-Contract-Probe-' + [guid]::NewGuid().ToString('N')
        $null = Call 'scene.create_entity' @{ name = $entity_name }
        $entities = Call 'scene.query_entities' @{ name = $entity_name; name_match = 'exact'; limit = 2 }
        if ($entities.items.Count -ne 1 -or $entities.has_more) {
            throw 'Created entity could not be resolved uniquely by public scene query'
        }
        $entity_guid = $entities.items[0].entity_guid
        $ground_name = 'S0-Ground-' + $probe_id
        $body_name = 'S0-FallingBox-' + $probe_id
        # Same component/property schema as the existing M4 recipe fixture, with no asset dependency.
        $recipe = @{ id = 's0_' + $probe_id; version = 1; entities = @(
            @{ id = 'ground'; name = $ground_name; position = @(0.0, -1.0, 0.0); components = @{
                'Ailu.ECS.RigidBody2DComponent' = @{ _type = 'kStatic' }
                'Ailu.ECS.Collider2DComponent' = @{ _preset = 'kWorldStatic'; _shapes = @(@{ _type = 'kBox'; _size = @(20.0, 1.0) }) }
            } },
            @{ id = 'body'; name = $body_name; position = @(0.0, 1.0, 0.0); components = @{
                'Ailu.ECS.RigidBody2DComponent' = @{ _type = 'kDynamic'; _gravity_scale = 1.0; _fixed_rotation = $true }
                'Ailu.ECS.Collider2DComponent' = @{ _preset = 'kWorldDynamic'; _shapes = @(@{ _type = 'kBox'; _size = @(1.0, 1.0) }) }
            } }
        ) }
        $before_preview = Call 'editor.get_state'
        $preview = Call 'game.recipe.preview' @{ recipe = $recipe }
        $after_preview = Call 'editor.get_state'
        if ($preview.conflicts.Count -ne 0 -or $before_preview.scene_edit_revision -ne $after_preview.scene_edit_revision -or
            $before_preview.entity_count -ne $after_preview.entity_count) {
            throw 'Recipe preview reported conflicts or mutated scene revision/entity count'
        }
        $null = Call 'game.recipe.apply' @{ recipe = $recipe; expected_scene_revision = $after_preview.scene_edit_revision }
        $bodies = Call 'scene.query_entities' @{ name = $body_name; name_match = 'exact'; limit = 2 }
        $grounds = Call 'scene.query_entities' @{ name = $ground_name; name_match = 'exact'; limit = 2 }
        if ($bodies.items.Count -ne 1 -or $grounds.items.Count -ne 1) {
            throw 'Recipe did not create exactly one falling body and ground'
        }
        $body_guid = $bodies.items[0].entity_guid
        $ground_guid = $grounds.items[0].entity_guid
        $run_id = 's0-' + $manifest.task + '-' + $probe_id
        $null = Call 'gameplay.start' @{ run_id = $run_id; max_steps = 120; seed = 0 }
        $run_active = $true
        $null = Call 'gameplay.step' @{ steps = 60 }
        $step_deadline = [DateTime]::UtcNow.AddSeconds(30)
        do {
            $status = Call 'gameplay.status'
            if ($status.state -eq 'failed' -or [DateTime]::UtcNow -gt $step_deadline) {
                throw 'Gameplay failed or did not reach requested fixed step 60'
            }
            if ($status.steps_completed -lt 60) {
                Start-Sleep -Milliseconds 100
            }
        } while ($status.steps_completed -lt 60)
        $snapshot = Call 'gameplay.snapshot' @{ max_entities = 3; entity_guids = @($entity_guid, $body_guid, $ground_guid); max_events = 128 }
        $actual_body = @($snapshot.entities | Where-Object { $_.entity_guid -eq $body_guid })
        $contacts = @($snapshot.events | Where-Object {
            $_.type -eq 'collision_begin' -and
            (($_.entity_guid -eq $body_guid -and $_.other_entity_guid -eq $ground_guid) -or
             ($_.entity_guid -eq $ground_guid -and $_.other_entity_guid -eq $body_guid))
        })
        if ($snapshot.status.run_id -ne $run_id -or $snapshot.status.step_index -ne 60 -or
            $snapshot.entities.Count -ne 3 -or $actual_body.Count -ne 1 -or -not $actual_body[0].has_rigidbody2d -or
            $actual_body[0].linear_velocity.Count -ne 2 -or $contacts.Count -eq 0 -or $snapshot.events_truncated) {
            throw 'Snapshot lost run/step/entity/2D velocity identity or the actual body-ground collision event'
        }
        foreach ($contact in $contacts) {
            if ($contact.normal.Count -ne 2 -or $contact.position.Count -ne 3 -or $contact.step -gt 60 -or $contact.step -le 0) {
                throw 'Legacy 2D collision event normal/position/step schema changed'
            }
        }
        $asserted = Call 'gameplay.assert' @{ assertions = @(
            @{ type = 'entity_exists'; entity_guid = $entity_guid },
            @{ type = 'value_within'; field = 'steps_completed'; value = 60; tolerance = 0 },
            @{ type = 'position_near'; entity_guid = $body_guid; position = @(0.0, 0.0, 0.0); tolerance = 0.15 },
            @{ type = 'event_occurred'; event_type = 'collision_begin' }
        ) }
        if (-not $asserted.passed -or $asserted.total -ne 4) {
            throw 'Public gameplay assertions failed'
        }
        $null = Call 'gameplay.stop'
        $run_active = $false
        $null = Call 'editor.undo' # Recipe transaction.
        $null = Call 'editor.undo' # Direct scene.create_entity probe.
        $null = Call 'scene.save' # Persist only this disposable project's restored scene before closing.
        $receipt.gameplay = @{ run_id = $run_id; step = 60; entity_guid = $entity_guid; body_guid = $body_guid; ground_guid = $ground_guid;
            assertions = $asserted; contacts = $contacts; body = $actual_body[0] }
    }
    $receipt.result = 'PASS'
}
catch {
    $receipt.error = "$_"
    throw
}
finally {
    if ($run_active -and $mcp -and -not $mcp.HasExited) {
        try { $null = Call 'gameplay.stop' @{ cancel = $true } } catch { $receipt.cleanup.gameplay_stop_error = "$_" }
    }
    if ($mcp) {
        if (-not $mcp.HasExited) {
            $mcp.StandardInput.Close()
            if (-not $mcp.WaitForExit(3000)) {
                $mcp.Kill()
                $mcp.WaitForExit()
                $receipt.cleanup.mcp_forced = $true
            }
        }
        $receipt.cleanup.mcp_exit_code = $mcp.ExitCode
        if ($mcp_stderr) {
            [IO.File]::WriteAllText((Join-Path $report_root 'mcp.stderr.txt'), $mcp_stderr.GetAwaiter().GetResult())
        }
        $mcp.Dispose()
    }
    if ($editor) {
        if (-not $editor.HasExited) {
            # EnumWindows includes hidden windows that Process.CloseMainWindow deliberately skips.
            $receipt.cleanup.close_messages_posted = RequestOwnedWindowClose $editor.Id
            if (-not $editor.WaitForExit(15000)) {
                $editor.Kill()
                $editor.WaitForExit()
                $receipt.cleanup.editor_forced = $true
            }
        }
        $receipt.cleanup.editor_exit_code = $editor.ExitCode
        foreach ($stream in @(@{ name = 'editor.stdout.txt'; pending = $editor_stdout }, @{ name = 'editor.stderr.txt'; pending = $editor_stderr })) {
            if ($stream.pending) {
                [IO.File]::WriteAllText((Join-Path $report_root $stream.name), $stream.pending.GetAwaiter().GetResult())
            }
        }
        $editor.Dispose()
    }
    # Editor deliberately retains its last session record. Archive/remove only this runner's completed session.
    if ((Test-Path -LiteralPath $session_path) -and $editor -and $receipt.cleanup.editor_exit_code -eq 0 -and
        -not $receipt.cleanup.editor_forced) {
        $completed_session = ReadJson $session_path
        if ($completed_session.pid -eq $receipt.editor_pid -and $completed_session.session_id -eq $receipt.session_id -and
            $completed_session.pipe_name -eq $receipt.pipe_name -and (FullPath $completed_session.project_path) -eq $manifest.project -and
            -not (Get-Process -Id $completed_session.pid -ErrorAction SilentlyContinue)) {
            Copy-Item -LiteralPath $session_path -Destination (Join-Path $report_root 'completed-session.json')
            Remove-Item -LiteralPath $session_path
            $receipt.cleanup.archived_owned_session = $true
        }
    }
    $receipt.cleanup.session_file_remaining = Test-Path -LiteralPath $session_path
    $cleanup_failed = $receipt.cleanup.editor_forced -or $receipt.cleanup.mcp_forced -or
        ($editor -and $receipt.cleanup.editor_exit_code -ne 0) -or
        ($mcp -and $receipt.cleanup.mcp_exit_code -ne 0) -or $receipt.cleanup.session_file_remaining
    if ($cleanup_failed) {
        $receipt.result = 'FAIL'
        $receipt.cleanup_error = 'Owned processes did not exit normally with code 0 with their owned retained session archived and removed'
    }
    WriteJson (Join-Path $report_root 'receipt.json') $receipt
    Write-Output ($receipt | ConvertTo-Json -Depth 12 -Compress)
    if ($cleanup_failed) {
        throw "S0 MCP process cleanup failed; see $report_root/receipt.json"
    }
}
