param(
    [Parameter(Mandatory)][string]$EditorDirectory,
    [Parameter(Mandatory)][string]$ProjectFile,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [Parameter(Mandatory)][string]$RuntimeSeedDirectory,
    [string]$EngineResourceDirectory,
    [string]$Scene = 'project://Scenes/M2Subresources.almap',
    [ValidateRange(0, 3600)][int]$WaitForResourceSeconds = 0,
    [ValidateRange(1, 600)][int]$StartupTimeoutSeconds = 180
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path $PSScriptRoot -Parent
. (Join-Path $repo 'Scripts/Parallel/Peripheral.Common.ps1')
$artifact_root = FullPath 'F:/AiluEngine/TestArtifacts'
$run_path = FullPath $OutputDirectory
$editor_source = FullPath $EditorDirectory
$project_source = FullPath $ProjectFile
$runtime_source = FullPath $RuntimeSeedDirectory
if (-not $EngineResourceDirectory) { $EngineResourceDirectory = Join-Path $repo 'Engine/Res' }
$engine_source = FullPath $EngineResourceDirectory
if (-not (IsWithin $run_path $artifact_root) -or (Test-Path -LiteralPath $run_path)) { throw 'Use a fresh F:/AiluEngine/TestArtifacts task directory' }
if (-not (IsWithin $project_source $artifact_root)) { throw 'Source project must be an existing private test fixture under F:/AiluEngine/TestArtifacts' }
if (-not (Test-Path -LiteralPath (Join-Path $editor_source 'Editor.exe'))) { throw 'Editor source executable is missing' }
if (-not (Test-Path -LiteralPath $project_source -PathType Leaf)) { throw 'Source .ailuproject file is missing' }
if (-not (Test-Path -LiteralPath (Join-Path $runtime_source 'dock_layout.json'))) { throw 'Runtime seed must contain an existing fixture dock_layout.json' }
if (-not (Test-Path -LiteralPath (Join-Path $engine_source 'assetdb.alasset'))) { throw 'Engine resource source has no asset database' }
NoReparse $run_path
NewDirectory $run_path
$env_before_temp = $env:TEMP
$env_before_tmp = $env:TMP
$lease = $null
$child = $null
try {
    $env:TEMP = Join-Path $run_path 'temp'
    $env:TMP = $env:TEMP
    NewDirectory $env:TEMP
    $editor_path = Join-Path $run_path 'bin'
    $project_path = Join-Path $run_path 'project'
    $runtime_path = Join-Path $run_path 'runtime'
    $profile_path = Join-Path $run_path 'profile'
    $engine_path = Join-Path $run_path 'engine-res'
    # Every destination is new and checked above; sources are only read. Skip diagnostic caches and prior process sessions.
    NewDirectory $editor_path
    & robocopy $editor_source $editor_path /E /COPY:DAT /DCOPY:DAT /R:1 /W:1 /XJ /NFL /NDL /NJH /NJS /NP /XF *.pdb *.ilk `
        /XD (Join-Path $editor_source 'cache') (Join-Path $editor_source 'log') (Join-Path $editor_source 'Saved') (Join-Path $editor_source 'RenderDocCapture') | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "Editor staging failed ($LASTEXITCODE)" }
    NewDirectory $project_path
    $project_directory = Split-Path $project_source -Parent
    & robocopy $project_directory $project_path /E /COPY:DAT /DCOPY:DAT /R:1 /W:1 /XJ /NFL /NDL /NJH /NJS /NP `
        /XD (Join-Path $project_directory '.ailu') (Join-Path $project_directory 'Build') `
        (Join-Path $project_directory 'Intermediate') (Join-Path $project_directory 'Saved') | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "Project staging failed ($LASTEXITCODE)" }
    CopyFresh $runtime_source $runtime_path
    CopyFresh $engine_source $engine_path
    # cbuffer.hlsli includes ../../../Inc/Render/ShaderInterop.h relative to engine-res/Shaders/hlsl.
    # Preserve that source dependency in the private staging tree instead of falling back to a missing include or a stale shader cache.
    $shader_interop_source = Join-Path $repo 'Engine/Inc/Render/ShaderInterop.h'
    $shader_interop_directory = Join-Path $run_path 'Inc/Render'
    NewDirectory $shader_interop_directory
    Copy-Item -LiteralPath $shader_interop_source -Destination (Join-Path $shader_interop_directory 'ShaderInterop.h')
    NewDirectory $profile_path
    foreach ($name in @('EditorConfig.json', 'EngineConfig.json', 'ObjectDetailLayout.json', 'imgui.ini')) {
        $seed = Join-Path $runtime_path $name
        if (Test-Path -LiteralPath $seed -PathType Leaf) { Copy-Item -LiteralPath $seed -Destination (Join-Path $profile_path $name) }
    }
    $project_file = Join-Path $project_path (Split-Path $project_source -Leaf)
    $editor_file = Join-Path $editor_path 'Editor.exe'
    $wait_started = [DateTime]::UtcNow
    while ($null -eq $lease) {
        $conflicts = @(Get-Process -ErrorAction Stop | Where-Object {
            $_.ProcessName -match '^(Editor|Player|Tracy|RenderDoc|qrenderdoc|renderdoccmd|RhiValidation|GpuWorkloadBenchmark)$'
        })
        $reason = ''
        if ($conflicts.Count) { $reason = 'WAITING_FOR_RESOURCE: ' + ($conflicts.Id -join ',') }
        else {
            try { $lease = AcquireResourceLock 'resource-lifetime-native' 'Desktop' }
            catch { if ($_.Exception.Message -notlike 'WAITING_FOR_RESOURCE:*') { throw }; $reason = $_.Exception.Message }
        }
        if ($lease) { break }
        WriteJson (Join-Path $run_path 'resource-wait.json') @{ reason = $reason; processes = @($conflicts | Select-Object ProcessName, Id, Path) }
        if ($WaitForResourceSeconds -eq 0 -or ([DateTime]::UtcNow - $wait_started).TotalSeconds -ge $WaitForResourceSeconds) { throw $reason }
        Start-Sleep -Seconds 5
    }
    $arguments = @(('"' + $project_file + '"'), '--scene', $Scene, '--automation-grant', 'all',
        '--editor-user-dir', ('"' + $profile_path + '"'), '--engine-res-root', ('"' + $engine_path + '"'),
        '--dock-layout', ('"' + (Join-Path $runtime_path 'dock_layout.json') + '"'))
    $child = Start-Process -FilePath $editor_file -ArgumentList $arguments -WorkingDirectory $runtime_path -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $run_path 'editor.stdout.log') -RedirectStandardError (Join-Path $run_path 'editor.stderr.log')
    $lease.owner.child_pid = $child.Id
    $lease.owner.child_start_ticks = $child.StartTime.ToUniversalTime().Ticks
    WriteLockOwner $lease.stream $lease.owner
    WriteJson (Join-Path $run_path 'host.json') @{
        pid = $child.Id; executable = $editor_file; project_file = $project_file; cwd = $runtime_path; arguments = $arguments
        start_ticks = $lease.owner.child_start_ticks; editor_sha256 = (Get-FileHash -LiteralPath $editor_file).Hash
        engine_sha256 = (Get-FileHash -LiteralPath (Join-Path $editor_path 'Engine_d.dll')).Hash
        engine_resource_root = $engine_path; editor_user_dir = $profile_path; scene = $Scene; lock = $lease.path
        note = 'All project, engine resource and profile writes target private copies. Editor resource files are read from the binary source root.'
    }
    $session_path = Join-Path $project_path '.ailu/editor_session.json'
    $deadline = [DateTime]::UtcNow.AddSeconds($StartupTimeoutSeconds)
    $ready = $false
    while (-not $child.HasExited -and [DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $session_path) {
            try { $session = ReadJson $session_path; $ready = $session.pid -eq $child.Id } catch { $ready = $false }
            if ($ready) { break }
        }
        Start-Sleep -Seconds 1
        $child.Refresh()
    }
    if (-not $ready) { throw "Private Editor did not publish its pinned session (PID $($child.Id))" }
    $python_file = 'C:/Users/BoomBac/AppData/Local/Python/pythoncore-3.14-64/python.exe'
    if (-not (Test-Path -LiteralPath $python_file)) { $python_file = (Get-Command python -CommandType Application -ErrorAction Stop).Source }
    & $python_file (Join-Path $repo 'Test/ResourceLifetimeHostWindow.py') --project $project_path --expected-pid $child.Id `
        --expected-executable $editor_file --output (Join-Path $run_path 'native-window')
    if ($LASTEXITCODE -ne 0) { throw 'Pinned private Editor read-only chrome / native-window readiness failed' }
    Write-Output "EDITOR_READY pid=$($child.Id) project=$project_file executable=$editor_file"
    # Keep the lease while the parent runs native drivers. Creating this unique sentinel requests a normal owned-window shutdown.
    while (-not $child.HasExited -and -not (Test-Path -LiteralPath (Join-Path $run_path 'stop-editor'))) { Start-Sleep -Seconds 1; $child.Refresh() }
    if (-not $child.HasExited) {
        $null = $child.CloseMainWindow()
        if (-not $child.WaitForExit(30000)) { throw 'Owned private Editor did not exit normally after WM_CLOSE' }
    }
    WriteJson (Join-Path $run_path 'exit.json') @{ exit_code = $child.ExitCode; normal_exit = $true; utc = [DateTime]::UtcNow.ToString('o') }
    Write-Output "EDITOR_EXIT code=$($child.ExitCode)"
} finally {
    if ($child -and -not $child.HasExited) {
        $null = $child.CloseMainWindow()
        if (-not $child.WaitForExit(10000)) {
            WriteJson (Join-Path $run_path 'cleanup-incomplete.json') @{ pid = $child.Id; still_alive = $true; note = 'No unrelated process was stopped' }
        }
    }
    if ($lease) { $lease.stream.Dispose() }
    $env:TEMP = $env_before_temp
    $env:TMP = $env_before_tmp
}
