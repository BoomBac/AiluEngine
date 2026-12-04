#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateSet('Initialize', 'New', 'Check', 'Status', 'Configure', 'Build', 'Invoke', 'Editor', 'PrepareMcp', 'Mcp', 'Remove')][string] $action,
    [string] $suite_root = 'F:\AiluEngine\Parallel\ai-peripheral',
    [string] $repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path,
    [string] $baseline = 'HEAD',
    [string] $plan_relative_path = 'Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint',
    [hashtable] $task_readmes = @{},
    [string] $task,
    [string] $packages,
    [string] $freetype = 'F:\AiluEngine\build\debug\_deps\ailu_freetype-src',
    [string[]] $targets = @(),
    [ValidateSet('Cpu', 'Gpu', 'Desktop')][string] $resource = 'Cpu',
    [string] $command_path,
    [string[]] $command_args = @(),
    [switch] $apply
)
. (Join-Path $PSScriptRoot 'Peripheral.Common.ps1')

function ValidatePlanRelativePath([string] $path) {
    if ([string]::IsNullOrWhiteSpace($path) -or [IO.Path]::IsPathRooted($path) -or $path -match '[:*?<>|"\x00-\x1f]' -or
        $path -match '(^|[\\/])\.\.?([\\/]|$)' -or $path -match '^[\\/]|[. \\/]$|[. ][\\/]') {
        throw "Invalid plan-relative path: $path"
    }
    return $path.Replace('\', '/')
}

function ResolvePlanSettings([string] $relative_path, [hashtable] $readmes) {
    $relative_path = ValidatePlanRelativePath $relative_path
    $resolved = @{}
    if ($readmes.Count -eq 0 -and $relative_path -eq 'Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint') {
        foreach ($entry in @{ s1 = 'S1-test-platform'; s2 = 'S2-shader-tools'; s3 = 'S3-asset-editors'; s4 = 'S4-asset-doctor';
            s5 = 'S5-game-samples'; s6 = 'S6-build-release'; s7 = 'S7-diagnostics' }.GetEnumerator()) {
            $resolved[$entry.Key] = "$($entry.Value)/README.md"
        }
    }
    foreach ($entry in $readmes.GetEnumerator()) {
        if ($entry.Key -notmatch '^[a-z][a-z0-9-]{0,39}$') {
            throw "Invalid task README key: $($entry.Key)"
        }
        $resolved[$entry.Key] = ValidatePlanRelativePath $entry.Value
    }
    return @{ relative_path = $relative_path; readmes = $resolved }
}

function ResolveTaskReadme($settings, [string] $task_name, [string] $destination) {
    $task_key = if ($settings.readmes.ContainsKey($task_name)) { $task_name } else { ($task_name -split '-')[0] }
    if ($settings.readmes.ContainsKey($task_key)) {
        return Join-Path $destination $settings.readmes[$task_key]
    }
    return 'Environment validation only; no implementation is assigned'
}

function InitializeSuite {
    $suite_root = FullPath $suite_root
    $repo = FullPath $repo
    $plan_settings = ResolvePlanSettings $plan_relative_path $task_readmes
    $plan_source = Join-Path $repo $plan_settings.relative_path
    if (-not (Test-Path -LiteralPath $plan_source -PathType Container)) {
        throw "Plan directory missing: $plan_source"
    }
    foreach ($readme in $plan_settings.readmes.Values) {
        if (-not (Test-Path -LiteralPath (Join-Path $plan_source $readme) -PathType Leaf)) {
            throw "Task README missing: $readme"
        }
    }
    $plan_snapshot = 'instructions/' + (Split-Path $plan_source -Leaf)
    if ([IO.Path]::GetDirectoryName($suite_root) -ne 'F:\AiluEngine\Parallel') { throw 'Suite must be a direct child of F:\AiluEngine\Parallel' }
    if (Test-Path -LiteralPath $suite_root) { throw 'Suite already exists; no files were replaced. Use Status or a new suite_root.' }
    NoReparse $suite_root
    $base_sha = (Git $repo @('rev-parse', '--verify', "$baseline^{commit}")) -join ''
    $common = FullPath ((Git $repo @('rev-parse', '--path-format=absolute', '--git-common-dir')) -join '')
    if (-not $packages) { $packages = Join-Path $repo 'Engine\Ext\Packages' }
    foreach ($required in @('fbxsdk\include\fbxsdk.h', 'dxc\lib\x64\dxcompiler.lib', 'JoltPhysics-5.6.0\Build\CMakeLists.txt')) {
        if (-not (Test-Path -LiteralPath (Join-Path $packages $required))) { throw "Required SDK missing: $required" }
    }
    if (-not (Test-Path -LiteralPath (Join-Path $freetype 'include\freetype\freetype.h'))) { throw 'FreeType 2.13.3 source is required' }
    $freetype_header = Get-Content -Raw -LiteralPath (Join-Path $freetype 'include\freetype\freetype.h')
    foreach ($definition in @('FREETYPE_MAJOR\s+2', 'FREETYPE_MINOR\s+13', 'FREETYPE_PATCH\s+3')) {
        if ($freetype_header -notmatch "#define\s+$definition\b") { throw 'FreeType provider must be version 2.13.3' }
    }
    $suite_id = [IO.Path]::GetFileName($suite_root)
    if ($suite_id -notmatch '^[a-z0-9][a-z0-9-]{0,49}$') { throw 'Suite directory name must be lowercase alphanumeric/hyphen, maximum 50 characters' }
    $artifact_root = "F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\$suite_id"
    if (Test-Path -LiteralPath $artifact_root) { throw 'Artifact directory already exists; choose a new suite_root' }
    NewDirectory $suite_root
    foreach ($directory in @('tasks', 'worktrees', 'build', 'artifacts', 'deps', 'instructions')) { NewDirectory (Join-Path $suite_root $directory) }
    NewDirectory $artifact_root
    $suite = @{ schema = 1; id = $suite_id; root = $suite_root; repo = $repo; git_common = $common; baseline = $base_sha;
        plan_relative_path = $plan_settings.relative_path; task_readmes = $plan_settings.readmes; plan_snapshot = $plan_snapshot;
        artifact_root = $artifact_root; deps = Join-Path $suite_root 'deps'; created_utc = [DateTime]::UtcNow.ToString('o'); state = 'preparing' }
    WriteJson (Join-Path $suite_root 'suite.json') $suite
    WriteJson (Join-Path $artifact_root 'baseline-status.json') @{
        baseline = $base_sha; status = @(Git $repo @('status', '--porcelain=v1', '--ignore-submodules')); packages_source = FullPath $packages;
        freetype_source = FullPath $freetype; available_sdks = @(Get-ChildItem -Directory -LiteralPath $packages | Select-Object -ExpandProperty Name)
    }
    # Never use the mutable existing build directory itself as a FetchContent source/provider.
    NewDirectory (Join-Path $suite.deps 'Packages')
    foreach ($name in @('fbxsdk', 'dxc', 'JoltPhysics-5.6.0')) { CopyFresh (Join-Path $packages $name) (Join-Path $suite.deps "Packages\$name") }
    CopyFresh $freetype (Join-Path $suite.deps 'freetype')
    $null = Git (Join-Path $suite.deps 'Packages\JoltPhysics-5.6.0') @('diff', '--quiet', 'HEAD', '--')
    $jolt_sha = (Git (Join-Path $suite.deps 'Packages\JoltPhysics-5.6.0') @('rev-parse', 'HEAD')) -join ''
    if ($jolt_sha -ne 'e77f175595e64cb44218cc9d9d56fc365ad0e36a') { throw 'Unexpected Jolt revision' }
    WriteJson (Join-Path $artifact_root 'dependencies-sha256.json') (FileInventory $suite.deps)
    MakeReadOnly $suite.deps
    CopyFresh $plan_source (Join-Path $suite_root $plan_snapshot)
    WriteJson (Join-Path $suite_root 'instructions\provenance.json') @{
        source = $plan_source; baseline = $base_sha; note = 'Documentation snapshot from coordinator working tree; not committed source baseline';
        sha256 = FileInventory (Join-Path $suite_root $plan_snapshot)
    }
    $suite.state = 'ready'
    WriteJson (Join-Path $suite_root 'suite.json') $suite
    return $suite
}

function NewTask($suite) {
    if ($suite.state -ne 'ready') { throw 'Suite initialization did not finish' }
    if ($task -notmatch '^[a-z][a-z0-9-]{0,39}$') { throw 'Invalid task name' }
    $manifest_path = Join-Path $suite.root "tasks\$task.json"
    $worktree = Join-Path $suite.root "worktrees\$task"
    $build = Join-Path $suite.root "build\$task"
    $binaries = Join-Path $suite.root "artifacts\$task"
    $tests = Join-Path $suite.artifact_root $task
    foreach ($path in @($manifest_path, $worktree, $build, $binaries, $tests)) {
        NoReparse $path
        if (Test-Path -LiteralPath $path) { throw "Task path already exists: $path" }
    }
    $branch = "codex/ai-peripheral/$($suite.id)/$task"
    $existing = & git.exe -C $suite.repo show-ref --verify --quiet "refs/heads/$branch"
    if ($LASTEXITCODE -eq 0) { throw "Branch already exists: $branch" }
    foreach ($path in @($build, $binaries, $tests)) { NewDirectory $path }
    $manifest = @{ schema = 1; suite_id = $suite.id; task = $task; baseline = $suite.baseline; branch = $branch; worktree = $worktree;
        build = $build; binaries = $binaries; player = Join-Path $binaries 'player'; tests = $tests; runtime = Join-Path $tests 'runtime';
        project = Join-Path $tests 'project'; state = 'preparing'; managed_files = @{} }
    WriteJson $manifest_path $manifest
    $null = Git $suite.repo @('worktree', 'add', '-b', $branch, $worktree, $suite.baseline)
    # Each submodule has its OWN checkout/index. Reuse local object databases, with no network dependency.
    $gitlinks = @(Git $worktree @('ls-tree', '-r', 'HEAD') | Where-Object { $_ -match '^160000 commit ' })
    foreach ($line in $gitlinks) {
        $parts = "$line" -split "`t", 2
        $path = $parts[1]
        $sha = ($parts[0] -split ' ')[2]
        $provider = Join-Path $suite.repo $path
        $null = Git $provider @('cat-file', '-e', "$sha^{commit}")
        $submodule_names = @(Git $worktree @('config', '-f', '.gitmodules', '--get-regexp', '^submodule\..*\.path$'))
        $entry = @($submodule_names | Where-Object { ($_ -split ' ', 2)[1] -eq $path })
        if ($entry.Count -ne 1) { throw "Missing submodule mapping: $path" }
        $name = (($entry[0] -split ' ', 2)[0] -replace '\.path$', '')
        $null = Git $worktree @('-c', 'protocol.file.allow=always', '-c', "$name.url=$provider", 'submodule', 'update', '--init', '--recursive',
            '--reference', $provider, '--', $path)
        if ((Git (Join-Path $worktree $path) @('rev-parse', 'HEAD')) -ne $sha) { throw "Submodule revision mismatch: $path" }
    }
    $upstream = ReadJson (Join-Path $worktree 'CMakePresets.json')
    Copy-Item -LiteralPath (Join-Path $worktree 'CMakePresets.json') -Destination (Join-Path $tests 'upstream-CMakePresets.json')
    foreach ($preset in $upstream.configurePresets) {
        $preset.name = 'upstream-' + $preset.name
        $preset.hidden = $true
        if ($preset.ContainsKey('inherits')) { $preset.inherits = @($preset.inherits | ForEach-Object { 'upstream-' + $_ }) }
    }
    # Project presets cannot be overridden by same-named user presets. Only this PRIVATE Worktree gets the bridge.
    WriteJson (Join-Path $worktree 'CMakePresets.json') @{ version = 6; configurePresets = @($upstream.configurePresets) }
    $cache = @{
        AiluBuildPath = $binaries.Replace('\', '/'); AILU_PLAYER_ARTIFACT_ROOT = $manifest.player.Replace('\', '/')
        CMAKE_INSTALL_PREFIX = (Join-Path $binaries 'install').Replace('\', '/')
        FETCHCONTENT_BASE_DIR = (Join-Path $build '_deps').Replace('\', '/')
        CMAKE_VS_DEBUGGER_WORKING_DIRECTORY = $manifest.runtime.Replace('\', '/')
        AILU_EXT_PACKAGES_DIR = (Join-Path $suite.deps 'Packages').Replace('\', '/')
        FETCHCONTENT_SOURCE_DIR_AILU_FREETYPE = (Join-Path $suite.deps 'freetype').Replace('\', '/')
        FETCHCONTENT_FULLY_DISCONNECTED = 'ON'; FETCHCONTENT_UPDATES_DISCONNECTED = 'ON'
        AILU_AHT_EXE_DIR = (Join-Path $worktree 'AiluHeadTool\bin\x64').Replace('\', '/')
        AILU_WITH_STREAMLINE = 'OFF'; AILU_WITH_FSR = 'OFF'; AILU_WITH_OIDN_GPU = 'OFF'
        AILU_ENABLE_TRACY = 'OFF'; AILU_BUILD_PLAYER = 'ON'; AILU_BUILD_EDITOR = 'ON'; AILU_ENABLE_LUA_SCRIPTING = 'ON'
    }
    WriteJson (Join-Path $worktree 'CMakeUserPresets.json') @{ version = 6;
        configurePresets = @(@{ name = 'debug'; inherits = 'upstream-debug'; binaryDir = $build.Replace('\', '/'); cacheVariables = $cache });
        buildPresets = @(@{ name = 'build-debug'; configurePreset = 'debug'; configuration = 'Debug'; jobs = 2 }) }
    $doc_relative = if ($suite.ContainsKey('plan_relative_path')) { $suite.plan_relative_path }
        else { 'Doc/exec-plans/active/AiluEngine_AI_Peripheral_Sprint' }
    $readmes = if ($suite.ContainsKey('task_readmes')) { $suite.task_readmes } else { @{} }
    $plan_settings = ResolvePlanSettings $doc_relative $readmes
    $doc_relative = $plan_settings.relative_path
    $snapshot = if ($suite.ContainsKey('plan_snapshot')) { ValidatePlanRelativePath $suite.plan_snapshot }
        else { 'instructions/AiluEngine_AI_Peripheral_Sprint' }
    $doc_destination = Join-Path $worktree $doc_relative
    if (Test-Path -LiteralPath $doc_destination) {
        # A committed plan wins; do not overwrite it with the coordinator's snapshot.
        $manifest.plan_source = 'committed baseline'
    }
    else {
        CopyFresh (Join-Path $suite.root $snapshot) $doc_destination
        $manifest.plan_source = 'coordinator documentation snapshot; see suite instructions/provenance.json'
        foreach ($file in (FileInventory $doc_destination).GetEnumerator()) { $manifest.managed_files["$doc_relative/$($file.Key)"] = $file.Value }
    }
    foreach ($directory in @('runtime', 'project', 'temp', 'dotnet-home', 'nuget', 'reports')) { NewDirectory (Join-Path $tests $directory) }
    foreach ($directory in @('Assets', 'Assets\Scenes', 'Config', 'Library\Artifacts', 'Intermediate\BuildCache', 'Saved', 'Build', '.ailu')) {
        NewDirectory (Join-Path $manifest.project $directory)
    }
    $scene_template = Join-Path $worktree 'Engine\Res\ProjTemplate\empty\Assets\Scenes\Main.almap'
    $startup_scene = if (Test-Path -LiteralPath $scene_template -PathType Leaf) { 'project://Scenes/Main.almap' } else { '' }
    WriteJson (Join-Path $manifest.project 'Peripheral.ailuproject') @{
        _file_version = 1; _project_name = "Peripheral-$task"; _engine_version = ''; _project_guid = [guid]::NewGuid().ToString();
        _company_name = 'LocalValidation'; _startup_scene = $startup_scene; _asset_directory = 'Assets'; _config_directory = 'Config';
        _library_directory = 'Library'; _intermediate_directory = 'Intermediate'; _saved_directory = 'Saved'; _build_directory = 'Build'
    }
    if ($startup_scene) {
        $scene = ReadJson $scene_template
        $scene._header._guid = [guid]::NewGuid().ToString()
        WriteJson (Join-Path $manifest.project 'Assets\Scenes\Main.almap') $scene
    }
    foreach ($file in @('EngineConfig.json', 'EditorConfig.json', 'dock_layout.json', 'imgui.ini')) {
        Copy-Item -LiteralPath (Join-Path $worktree "Editor\$file") -Destination (Join-Path $manifest.runtime $file)
    }
    $editor_config = ReadJson (Join-Path $manifest.runtime 'EditorConfig.json')
    $editor_config._scene_path = ''
    WriteJson (Join-Path $manifest.runtime 'EditorConfig.json') $editor_config
    foreach ($file in @('CMakePresets.json', 'CMakeUserPresets.json')) {
        $manifest.managed_files[$file] = (Get-FileHash -LiteralPath (Join-Path $worktree $file)).Hash
    }
    $manifest.state = 'ready'
    WriteJson $manifest_path $manifest
    $tool = Join-Path $PSScriptRoot 'PeripheralWorkspace.ps1'
    $task_plan = ResolveTaskReadme $plan_settings $task $doc_destination
    $launch = @"
# Task: $task
Baseline: $($suite.baseline)
Worktree: $worktree
Branch: $branch
Plan provenance: $($manifest.plan_source)
Task README: $task_plan

Environment preparation only. Implementation has NOT been started.
When separately authorized to implement, read AGENTS.md, the plan PARALLEL_PROTOCOL.md, your task README/progress and current milestone.
Use only this Worktree and task write allowlist. Do not commit the managed CMakePresets bridge, user presets or copied plan snapshot.
Shared SDK snapshots are read-only. Do not run setup or build-develop. Do not launch Editor/Player/GPU tests outside the resource wrapper.

PowerShell:
    & '$tool' -action Check -suite_root '$($suite.root)' -task '$task'
    & '$tool' -action Configure -suite_root '$($suite.root)' -task '$task'
    & '$tool' -action Build -suite_root '$($suite.root)' -task '$task'
    & '$tool' -action PrepareMcp -suite_root '$($suite.root)' -task '$task'
    & '$tool' -action Editor -suite_root '$($suite.root)' -task '$task'
    # Editor holds its lock until closed. Start Mcp in another PowerShell while this task Editor is running.
    & '$tool' -action Mcp -suite_root '$($suite.root)' -task '$task'
    & '$tool' -action Status -suite_root '$($suite.root)'
    & '$tool' -action Remove -suite_root '$($suite.root)' -task '$task'

Configure uses cmake --preset debug; Build uses cmake --build --preset build-debug in the Worktree.
Build may select -targets @('AiluHeadTool','RhiDeviceCapsSmoke') for environment verification.
Editor uses the private runtime cwd, --editor-user-dir AND --dock-layout to avoid writing Editor/dock_layout.json.
Mcp requires a live matching session and uses explicit --project. Configure the client with the Mcp command; do not edit a global MCP config.
"@
    [IO.File]::WriteAllText((Join-Path $tests 'START-HERE.md'), $launch, [Text.UTF8Encoding]::new($false))
    return $manifest
}

function FinishRemoval($suite, $manifest) {
    $record = ReadJson (Join-Path $manifest.tests 'cleanup-archive.json')
    $archive = FullPath $record.path
    if (-not (IsWithin $archive (Join-Path $suite.root 'archive')) -or
        -not (IsWithin $manifest.worktree (Join-Path $suite.root 'worktrees'))) { throw 'Cleanup boundary violation' }
    NoReparse $archive
    NoReparse $manifest.worktree
    $archived_files = FileInventory $archive
    if (($record.sha256 | ConvertTo-Json -Compress -Depth 10) -cne ($archived_files | ConvertTo-Json -Compress -Depth 10)) {
        throw 'Archive changed; cleanup refused'
    }
    $registered = @(Git $suite.repo @('worktree', 'list', '--porcelain') | Where-Object {
        "$_" -eq ('worktree ' + $manifest.worktree.Replace('\', '/'))
    }).Count -gt 0
    if ($registered) {
        try { $null = Git $suite.repo @('worktree', 'remove', '--force', $manifest.worktree) }
        catch {
            $still_registered = @(Git $suite.repo @('worktree', 'list', '--porcelain') | Where-Object {
                "$_" -eq ('worktree ' + $manifest.worktree.Replace('\', '/'))
            }).Count -gt 0
            if ($still_registered) { throw }
            # Git for Windows can unregister a submodule Worktree before failing to remove all files.
            # Verify the surviving subset against the complete archive before native PowerShell cleanup.
        }
    }
    if (Test-Path -LiteralPath $manifest.worktree) {
        if (@(Get-ChildItem -Force -Recurse -LiteralPath $manifest.worktree -Attributes ReparsePoint).Count) { throw 'Cleanup refuses remaining path aliases' }
        $remaining = FileInventory $manifest.worktree
        foreach ($entry in $remaining.GetEnumerator()) {
            if (-not $record.sha256.Contains($entry.Key) -or $record.sha256[$entry.Key] -ne $entry.Value) {
                throw "Unarchived remaining file; cleanup refused: $($entry.Key)"
            }
        }
        # Both resolved absolute targets were checked above. Do not cross into any linked directory.
        Remove-Item -LiteralPath $manifest.worktree -Recurse -Force
    }
    $manifest.state = 'archived'
    $manifest.archive = $archive
    WriteJson (Join-Path $suite.root "tasks\$($manifest.task).json") $manifest
    return [pscustomobject]@{ action = 'ARCHIVED'; task = $manifest.task; archive = $archive; branch_retained = $manifest.branch }
}

function RemoveTask($suite, $manifest) {
    if ($manifest.state -ne 'removing') { $null = CheckTask $suite $manifest }
    $active = @(ManagedProcesses $manifest)
    if ($active.Count) { throw "Task has running processes: $($active.ProcessId -join ', ')" }
    $task_lock = [IO.File]::Open((Join-Path $suite.root "tasks\$($manifest.task).lock"), 'OpenOrCreate', 'ReadWrite', 'None')
    try {
        if ($manifest.state -eq 'removing') {
            if (-not $apply) {
                return [pscustomobject]@{ action = 'PREVIEW'; note = 'Resume verified archived-source cleanup with -apply'; task = $manifest.task }
            }
            return FinishRemoval $suite $manifest
        }
        $dirty = @(Git $manifest.worktree @('status', '--porcelain=v1', '--untracked-files=all', '--ignore-submodules=none'))
        foreach ($line in $dirty) {
            $relative = "$line".Substring(3).Replace('\', '/').Trim('"')
            if (-not $manifest.managed_files.ContainsKey($relative)) { throw "Cleanup refused: unreviewed change $line" }
            if ((Get-FileHash -LiteralPath (Join-Path $manifest.worktree $relative)).Hash -ne $manifest.managed_files[$relative]) {
                throw "Cleanup refused: managed file was edited $relative"
            }
            if ("$line".Substring(0, 1) -ne ' ' -and "$line".Substring(0, 2) -ne '??') { throw 'Cleanup refused: staged changes' }
        }
        $archive = Join-Path $suite.root ("archive\{0}-{1}" -f $manifest.task, [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssffff'))
        if (-not $apply) {
            return [pscustomobject]@{ action = 'PREVIEW'; worktree = $manifest.worktree; archive = $archive;
                retained = @($manifest.build, $manifest.binaries, $manifest.tests, $manifest.branch);
                note = 'Repeat with -apply; source and source-local binaries are archived first' }
        }
        # Final absolute boundary checks immediately before Git performs recursive removal.
        if (-not (IsWithin $manifest.worktree (Join-Path $suite.root 'worktrees')) -or
            -not (IsWithin $archive (Join-Path $suite.root 'archive'))) { throw 'Cleanup boundary violation' }
        NoReparse $manifest.worktree
        NoReparse $archive
        CopyFresh $manifest.worktree $archive
        $before = FileInventory $manifest.worktree
        $after = FileInventory $archive
        if (($before | ConvertTo-Json -Compress -Depth 10) -cne ($after | ConvertTo-Json -Compress -Depth 10)) {
            throw 'Archive hash mismatch; source retained'
        }
        WriteJson (Join-Path $manifest.tests 'cleanup-archive.json') @{
            path = $archive; sha256 = $before; head = (Git $manifest.worktree @('rev-parse', 'HEAD')) -join ''; branch = $manifest.branch
        }
        # Persist the recovery point BEFORE Git can partially unregister/remove a Windows Worktree.
        $manifest.state = 'removing'
        WriteJson (Join-Path $suite.root "tasks\$($manifest.task).json") $manifest
        return FinishRemoval $suite $manifest
    }
    finally { $task_lock.Dispose() }
}

if ($action -eq 'Initialize') { InitializeSuite; return }
$suite = ReadSuite $suite_root
if ($action -eq 'New') { NewTask $suite; return }
if ($action -eq 'Status') {
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $suite.root 'tasks') -Filter '*.json' -File) {
        $manifest = ReadTask $suite ([IO.Path]::GetFileNameWithoutExtension($file.Name))
        $status = if ($manifest.state -in @('archived', 'removing')) { @() } else { @(Git $manifest.worktree @('status', '--short', '--ignore-submodules')) }
        $guard = if ($manifest.state -eq 'removing') { 'CLEANUP_PENDING' } else { 'ARCHIVED' }
        $active = @()
        if ($manifest.state -notin @('archived', 'removing')) {
            try { $guard = (CheckTask $suite $manifest).result } catch { $guard = "FAIL: $_" }
            $active = @(ManagedProcesses $manifest | Select-Object ProcessId, Name)
        }
        [pscustomobject]@{ task = $manifest.task; state = $manifest.state; branch = $manifest.branch; baseline = $manifest.baseline;
            worktree = $manifest.worktree; guard = $guard; processes = $active; changes = $status; startup = Join-Path $manifest.tests 'START-HERE.md' }
    }
    return
}
$manifest = ReadTask $suite $task
switch ($action) {
    'Check' { CheckTask $suite $manifest }
    'Configure' { InvokeTaskProcess $suite $manifest Cpu 'cmake' @('--preset', 'debug') $manifest.worktree }
    'Build' {
        $build_args = @('--build', '--preset', 'build-debug')
        if ($targets.Count) { $build_args += '--target'; $build_args += $targets }
        InvokeTaskProcess $suite $manifest Cpu 'cmake' $build_args $manifest.worktree
    }
    'Invoke' { InvokeTaskProcess $suite $manifest $resource $command_path $command_args }
    'Editor' {
        if ($command_args.Count) { throw 'Editor arguments are fixed; use an audited task runner via Invoke for custom acceptance tests' }
        $editor = Join-Path $manifest.binaries 'out\editor\bin\x64\debug\Editor.exe'
        InvokeTaskProcess $suite $manifest Desktop $editor @((Join-Path $manifest.project 'Peripheral.ailuproject'),
            '--editor-user-dir', $manifest.runtime, '--dock-layout', (Join-Path $manifest.runtime 'dock_layout.json'))
    }
    'PrepareMcp' {
        # Existing NuGet packages are an input-only fallback. All restored/new state stays under the task's NUGET_PACKAGES.
        $nuget_fallback = Join-Path ([Environment]::GetFolderPath('UserProfile')) '.nuget\packages'
        if (-not (Test-Path -LiteralPath $nuget_fallback)) { throw 'Existing local NuGet reference packs are required for offline MCP preparation' }
        $offline_source = Join-Path $manifest.tests 'offline-nuget-source'
        NewDirectory $offline_source
        InvokeTaskProcess $suite $manifest Cpu 'dotnet' @('build',
            (Join-Path $manifest.worktree 'Tools\AiluMcpServer\AiluMcpServer.csproj'), '--configuration', 'Debug',
            '--output', (Join-Path $manifest.binaries 'mcp'),
            '--source', $offline_source, "-p:RestoreFallbackFolders=$nuget_fallback", '-p:NuGetAudit=false', '-p:UseSharedCompilation=false',
            "-p:BaseIntermediateOutputPath=$($manifest.build)\mcp-obj\")
    }
    'Mcp' {
        $null = CheckTask $suite $manifest
        $session_path = Join-Path $manifest.project '.ailu\editor_session.json'
        if (-not (Test-Path -LiteralPath $session_path)) { throw 'Start this task Editor first; no MCP session exists' }
        $session = ReadJson $session_path
        if (-not (Get-Process -Id $session.pid -ErrorAction SilentlyContinue)) { throw 'Stale MCP session; start this task Editor first' }
        # MCP must attach while Editor holds the task/GPU lock; it does not acquire another lock or produce setup stdout.
        $mcp_dll = Join-Path $manifest.binaries 'mcp\AiluMcpServer.dll'
        if (-not (Test-Path -LiteralPath $mcp_dll)) { throw 'Run PrepareMcp before starting Editor' }
        $start_info = [Diagnostics.ProcessStartInfo]::new((ResolveApplication 'dotnet'))
        $start_info.UseShellExecute = $false
        $start_info.WorkingDirectory = $manifest.runtime
        foreach ($argument in @($mcp_dll, '--project', $manifest.project)) { $start_info.ArgumentList.Add($argument) }
        foreach ($name in @('TEMP', 'TMP')) { $start_info.Environment[$name] = Join-Path $manifest.tests 'temp' }
        $process = [Diagnostics.Process]::Start($start_info)
        try { $process.WaitForExit(); if ($process.ExitCode -ne 0) { throw 'MCP server failed' } }
        finally { $process.Dispose() }
    }
    'Remove' { RemoveTask $suite $manifest }
}
