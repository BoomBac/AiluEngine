Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function FullPath([string] $path) {
    $result = [IO.Path]::GetFullPath($path).TrimEnd('\', '/')
    if ($result -notmatch '^[A-Za-z]:\\' -or $result.Contains('[') -or $result.Contains(']')) { throw "Expected a local absolute path: $path" }
    return $result
}

function IsWithin([string] $path, [string] $parent) {
    return (FullPath $path).StartsWith((FullPath $parent) + '\', [StringComparison]::OrdinalIgnoreCase)
}

function IsCloudReparse([string] $path) {
    if (-not ('PeripheralFileSystem' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class PeripheralFileSystem {
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr FindFirstFileW(string path, IntPtr data);
    [DllImport("kernel32.dll")]
    private static extern bool FindClose(IntPtr handle);
    public static bool IsCloud(string path) {
        IntPtr data = Marshal.AllocHGlobal(592);
        try {
            IntPtr handle = FindFirstFileW(path, data);
            if (handle == new IntPtr(-1)) throw new System.ComponentModel.Win32Exception(Marshal.GetLastWin32Error());
            try {
                uint tag = unchecked((uint)Marshal.ReadInt32(data, 36));
                return (tag & 0xffff0fffu) == 0x9000001au;
            }
            finally { FindClose(handle); }
        }
        finally { Marshal.FreeHGlobal(data); }
    }
}
'@
    }
    return [PeripheralFileSystem]::IsCloud($path)
}

function NoReparse([string] $path, [bool] $allow_cloud = $false) {
    $cursor = FullPath $path
    while ($cursor) {
        if (Test-Path -LiteralPath $cursor) {
            if ((Get-Item -Force -LiteralPath $cursor).Attributes -band [IO.FileAttributes]::ReparsePoint) {
                if (-not ($allow_cloud -and (IsCloudReparse $cursor))) { throw "Reparse point refused: $cursor" }
            }
        }
        $cursor = [IO.Path]::GetDirectoryName($cursor)
    }
}

function NewDirectory([string] $path) {
    NoReparse $path
    [IO.Directory]::CreateDirectory($path) | Out-Null
}

function WriteJson([string] $path, $value) {
    NoReparse $path
    [IO.File]::WriteAllText($path, ($value | ConvertTo-Json -Depth 30) + "`n", [Text.UTF8Encoding]::new($false))
}

function ReadJson([string] $path) {
    return Get-Content -Raw -LiteralPath $path | ConvertFrom-Json -AsHashtable
}

function Git([string] $directory, [string[]] $git_args) {
    $output = & git.exe -C $directory @git_args 2>&1
    if ($LASTEXITCODE -ne 0) { throw "git $($git_args -join ' ') failed: $($output -join "`n")" }
    return $output
}

function ResolveApplication([string] $name) {
    return (Get-Command $name -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
}

function CopyFresh([string] $source, [string] $destination) {
    if (Test-Path -LiteralPath $destination) { throw "Refusing to overwrite: $destination" }
    NoReparse $source $true
    NoReparse $destination
    foreach ($item in Get-ChildItem -Force -Recurse -LiteralPath $source -Attributes ReparsePoint) {
        if (-not (IsCloudReparse $item.FullName)) { throw "Source contains path aliases: $($item.FullName)" }
    }
    NewDirectory $destination
    & robocopy $source $destination /E /COPY:DAT /DCOPY:DAT /R:1 /W:1 /XJ /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE): $source" }
}

function FileInventory([string] $directory) {
    $entries = [ordered]@{}
    foreach ($file in Get-ChildItem -Force -File -Recurse -LiteralPath $directory | Sort-Object FullName) {
        $relative = [IO.Path]::GetRelativePath($directory, $file.FullName).Replace('\', '/')
        $entries[$relative] = (Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName).Hash
    }
    return $entries
}

function MakeReadOnly([string] $directory) {
    # Apply only to a NEW managed snapshot, never to the original checkout or SDK installation.
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent().User
    $acl = [Security.AccessControl.DirectorySecurity]::new()
    $acl.SetOwner($identity)
    $acl.SetAccessRuleProtection($true, $false)
    $inherit = [Security.AccessControl.InheritanceFlags]'ContainerInherit,ObjectInherit'
    $propagate = [Security.AccessControl.PropagationFlags]::None
    $allow = [Security.AccessControl.AccessControlType]::Allow
    $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($identity, 'ReadAndExecute', $inherit, $propagate, $allow))
    $system_sid = [Security.Principal.SecurityIdentifier]::new('S-1-5-18')
    $acl.AddAccessRule([Security.AccessControl.FileSystemAccessRule]::new($system_sid, 'FullControl', $inherit, $propagate, $allow))
    Set-Acl -LiteralPath $directory -AclObject $acl
    $probe = Join-Path $directory '.write-probe'
    try { [IO.File]::WriteAllText($probe, 'unexpected write'); throw 'SNAPSHOT_WRITABLE' }
    catch [UnauthorizedAccessException] { return }
    throw "Read-only snapshot verification failed: $directory"
}

function ReadSuite([string] $suite_root) {
    $suite_root = FullPath $suite_root
    if ([IO.Path]::GetDirectoryName($suite_root) -ne 'F:\AiluEngine\Parallel') { throw 'Suite must be a direct child of F:\AiluEngine\Parallel' }
    NoReparse $suite_root
    $suite = ReadJson (Join-Path $suite_root 'suite.json')
    if ($suite.schema -ne 1 -or $suite.root -ne $suite_root) { throw 'Invalid suite identity' }
    if ($suite.artifact_root -ne "F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\$($suite.id)") { throw 'Invalid artifact root' }
    if ((FullPath ((Git $suite.repo @('rev-parse', '--path-format=absolute', '--git-common-dir')) -join '')) -ne $suite.git_common) {
        throw 'Git common directory changed'
    }
    foreach ($path in @($suite.artifact_root, $suite.deps)) { NoReparse $path }
    if ($suite.deps -ne (Join-Path $suite.root 'deps')) { throw 'Invalid dependency root' }
    return $suite
}

function ReadTask($suite, [string] $task) {
    if ($task -notmatch '^[a-z][a-z0-9-]{0,39}$') { throw 'Task must use lowercase letters, digits and hyphens (maximum 40 characters)' }
    $manifest = ReadJson (Join-Path $suite.root "tasks\$task.json")
    $expected = @{
        worktree = Join-Path $suite.root "worktrees\$task"
        build = Join-Path $suite.root "build\$task"
        binaries = Join-Path $suite.root "artifacts\$task"
        player = Join-Path $suite.root "artifacts\$task\player"
        tests = Join-Path $suite.artifact_root $task
        runtime = Join-Path $suite.artifact_root "$task\runtime"
        project = Join-Path $suite.artifact_root "$task\project"
    }
    if ($manifest.task -ne $task -or $manifest.suite_id -ne $suite.id -or $manifest.baseline -ne $suite.baseline) { throw 'Task identity mismatch' }
    foreach ($key in $expected.Keys) {
        if ($manifest[$key] -ne $expected[$key]) { throw "Managed path changed: $key" }
        NoReparse $expected[$key]
    }
    if ($manifest.branch -ne "codex/ai-peripheral/$($suite.id)/$task") { throw 'Task branch changed' }
    return $manifest
}

function ManagedProcesses($manifest) {
    # CIM is required here: Get-Process alone cannot reliably attribute console helpers to a task.
    $processes = @(Get-CimInstance Win32_Process -ErrorAction Stop)
    return @($processes | Where-Object {
        $_.ProcessId -ne $PID -and ($_.ExecutablePath -and
            ((IsWithin $_.ExecutablePath $manifest.worktree) -or (IsWithin $_.ExecutablePath $manifest.binaries)))
    })
}

function CheckTask($suite, $manifest) {
    if ($manifest.state -ne 'ready') { throw 'Task setup is incomplete; inspect its manifest and setup log' }
    $actual_common = FullPath ((Git $manifest.worktree @('rev-parse', '--path-format=absolute', '--git-common-dir')) -join '')
    if ($actual_common -ne (FullPath $suite.git_common)) { throw 'Worktree belongs to another repository' }
    if ((Git $manifest.worktree @('branch', '--show-current')) -ne $manifest.branch) { throw 'Worktree branch changed' }
    $null = Git $manifest.worktree @('merge-base', '--is-ancestor', $suite.baseline, 'HEAD')
    foreach ($path in @($manifest.worktree, $manifest.build, $manifest.binaries, $manifest.tests)) {
        if (@(Get-ChildItem -Force -Recurse -LiteralPath $path -Attributes ReparsePoint).Count) { throw "Writable tree contains reparse points: $path" }
    }
    foreach ($file in @('CMakePresets.json', 'CMakeUserPresets.json')) {
        if ((Get-FileHash -LiteralPath (Join-Path $manifest.worktree $file)).Hash -ne $manifest.managed_files[$file]) { throw "Managed preset changed: $file" }
    }
    $presets = ReadJson (Join-Path $manifest.worktree 'CMakeUserPresets.json')
    $preset = $presets.configurePresets[0]
    if ($preset.binaryDir -ne $manifest.build.Replace('\', '/') -or
        $preset.cacheVariables.AiluBuildPath -ne $manifest.binaries.Replace('\', '/') -or
        $preset.cacheVariables.AILU_EXT_PACKAGES_DIR -ne (Join-Path $suite.deps 'Packages').Replace('\', '/')) { throw 'Unsafe preset paths' }
    $cache_path = Join-Path $manifest.build 'CMakeCache.txt'
    if (Test-Path -LiteralPath $cache_path) {
        $cache = Get-Content -LiteralPath $cache_path
        $paths = @{
            CMAKE_HOME_DIRECTORY = $manifest.worktree
            CMAKE_CACHEFILE_DIR = $manifest.build
            AiluBuildPath = $manifest.binaries
            AILU_PLAYER_ARTIFACT_ROOT = $manifest.player
            AILU_EXT_PACKAGES_DIR = Join-Path $suite.deps 'Packages'
            FETCHCONTENT_SOURCE_DIR_AILU_FREETYPE = Join-Path $suite.deps 'freetype'
            AILU_AHT_EXE_DIR = Join-Path $manifest.worktree 'AiluHeadTool\bin\x64'
            CMAKE_INSTALL_PREFIX = Join-Path $manifest.binaries 'install'
            FETCHCONTENT_BASE_DIR = Join-Path $manifest.build '_deps'
        }
        foreach ($key in $paths.Keys) {
            $line = @($cache | Where-Object { $_ -match "^${key}:[^=]+=" })
            if ($line.Count -ne 1 -or (FullPath ($line[0] -replace '^[^=]+=', '')) -ne (FullPath $paths[$key])) { throw "Unsafe CMake cache: $key" }
        }
    }
    $submodules = @(Git $manifest.worktree @('submodule', 'status', '--recursive'))
    if (@($submodules | Where-Object { "$_" -match '^[-+U]' }).Count) { throw 'Submodule is missing or has changed revision' }
    $descriptor = ReadJson (Join-Path $manifest.project 'Peripheral.ailuproject')
    foreach ($key in @('asset', 'config', 'library', 'intermediate', 'saved', 'build')) {
        $relative = $descriptor["_${key}_directory"]
        if ([IO.Path]::IsPathRooted($relative) -or $relative -match '(^|[\\/])\.\.([\\/]|$)') { throw "Unsafe project directory: $key" }
        NoReparse (Join-Path $manifest.project $relative)
    }
    foreach ($variable in Get-ChildItem Env:) {
        if ($variable.Name -like 'AILU_*') { throw "Inherited engine override must be cleared before launch: $($variable.Name)" }
    }
    $session_path = Join-Path $manifest.project '.ailu\editor_session.json'
    if (Test-Path -LiteralPath $session_path) {
        $session = ReadJson $session_path
        if ((FullPath $session.project_path) -ne $manifest.project -or $session.pipe_name -notmatch '^\\\\\.\\pipe\\ailu_editor_') {
            throw 'Session project/pipe mismatch'
        }
        $process = Get-Process -Id $session.pid -ErrorAction SilentlyContinue
        if ($process -and (FullPath $process.Path) -ne (Join-Path $manifest.binaries 'out\editor\bin\x64\debug\Editor.exe')) {
            throw 'Session PID belongs to a different executable'
        }
    }
    return [pscustomobject]@{ task = $manifest.task; result = 'PASS'; baseline = $manifest.baseline; worktree = $manifest.worktree }
}

function WriteLockOwner($stream, $owner) {
    $bytes = [Text.Encoding]::UTF8.GetBytes(($owner | ConvertTo-Json -Compress))
    $stream.Position = 0
    $stream.SetLength(0)
    $stream.Write($bytes, 0, $bytes.Length)
    $stream.Flush($true)
}

function AcquireResourceLock([string] $task, [string] $resource) {
    # One fixed machine-wide file for BOTH GPU and desktop; existence alone never establishes ownership.
    $directory = 'F:\AiluEngine\TestArtifacts\AI-Peripheral-Sprint\_locks'
    NewDirectory $directory
    $path = Join-Path $directory 'gpu-desktop.lock'
    NoReparse $path
    try { $stream = [IO.File]::Open($path, [IO.FileMode]::OpenOrCreate, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None) }
    catch [IO.IOException] { throw "WAITING_FOR_RESOURCE: GPU/Desktop is held by another process ($path)" }
    try {
        if ($stream.Length) {
            $reader = [IO.StreamReader]::new($stream, [Text.Encoding]::UTF8, $true, 1024, $true)
            $previous = $reader.ReadToEnd() | ConvertFrom-Json -AsHashtable
            $reader.Dispose()
            if ($previous.child_pid) {
                $child = Get-Process -Id $previous.child_pid -ErrorAction SilentlyContinue
                if ($child) {
                    $child_start_ticks = $null
                    $child_start_from_cim = $false
                    try {
                        $child_start = $child.StartTime
                        if ($null -ne $child_start) { $child_start_ticks = $child_start.ToUniversalTime().Ticks }
                    } catch {}
                    if ($null -eq $child_start_ticks) {
                        try {
                            $creation_date = (Get-CimInstance Win32_Process -Filter "ProcessId = $($previous.child_pid)" -ErrorAction Stop).CreationDate
                            if ($null -ne $creation_date) {
                                $child_start_ticks = ([DateTime]$creation_date).ToUniversalTime().Ticks
                                $child_start_from_cim = $true
                            }
                        } catch {}
                    }
                    if ($null -eq $child_start_ticks) {
                        throw "WAITING_FOR_RESOURCE: cannot establish start time for prior child process $($previous.child_pid)"
                    }
                    # CIM has microsecond precision; do not mistake its sub-microsecond truncation for PID reuse.
                    if ($child_start_ticks -eq $previous.child_start_ticks -or
                        ($child_start_from_cim -and [Math]::Abs($child_start_ticks - [long]$previous.child_start_ticks) -lt 10)) {
                        throw "WAITING_FOR_RESOURCE: prior child process $($previous.child_pid) is still running"
                    }
                }
            }
        }
        $owner = @{ task = $task; resource = $resource; pid = $PID; machine = [Environment]::MachineName;
            run = [guid]::NewGuid().ToString('N'); utc = [DateTime]::UtcNow.ToString('o'); child_pid = 0; child_start_ticks = 0 }
        WriteLockOwner $stream $owner
        return @{ stream = $stream; owner = $owner; path = $path }
    }
    catch { $stream.Dispose(); throw }
}

function InvokeTaskProcess($suite, $manifest, [string] $resource, [string] $command_path, [string[]] $command_args,
    [string] $working_directory = '') {
    $null = CheckTask $suite $manifest
    if ($resource -eq 'Cpu' -and [IO.Path]::GetFileName($command_path) -in @('Editor.exe', 'Player.exe')) {
        throw 'Editor/Player requires Desktop or Gpu resource ownership'
    }
    $task_lock = $null
    $resource_lock = $null
    $process = $null
    if (-not $working_directory) { $working_directory = $manifest.runtime }
    if (-not ((IsWithin $working_directory $manifest.tests) -or $working_directory -eq $manifest.worktree)) { throw 'Unsafe working directory' }
    try {
        $task_lock = [IO.File]::Open((Join-Path $suite.root "tasks\$($manifest.task).lock"), 'OpenOrCreate', 'ReadWrite', 'None')
        if ($resource -ne 'Cpu') {
            $resource_lock = AcquireResourceLock $manifest.task $resource
            $conflicts = @(Get-Process -ErrorAction Stop | Where-Object { $_.ProcessName -match '^(Editor|Player|Tracy|RenderDoc|qrenderdoc)$' })
            if ($conflicts.Count) { throw "Conflicting native processes: $($conflicts.Id -join ', '); close or coordinate them first" }
        }
        $start_info = [Diagnostics.ProcessStartInfo]::new()
        if ([IO.Path]::GetExtension($command_path) -eq '.ps1') {
            $start_info.FileName = ResolveApplication 'pwsh'
            foreach ($argument in @('-NoProfile', '-File', (FullPath $command_path))) { $start_info.ArgumentList.Add($argument) }
        }
        else { $start_info.FileName = ResolveApplication $command_path }
        foreach ($argument in $command_args) { $start_info.ArgumentList.Add($argument) }
        $start_info.UseShellExecute = $false
        $start_info.WorkingDirectory = $working_directory
        foreach ($name in @('TEMP', 'TMP')) { $start_info.Environment[$name] = Join-Path $manifest.tests 'temp' }
        $start_info.Environment['DOTNET_CLI_HOME'] = Join-Path $manifest.tests 'dotnet-home'
        $start_info.Environment['NUGET_PACKAGES'] = Join-Path $manifest.tests 'nuget'
        $start_info.Environment['DOTNET_CLI_TELEMETRY_OPTOUT'] = '1'
        $start_info.Environment['DOTNET_GENERATE_ASPNET_CERTIFICATE'] = 'false'
        $start_info.Environment['DOTNET_SKIP_FIRST_TIME_EXPERIENCE'] = '1'
        $start_info.Environment['DOTNET_NOLOGO'] = '1'
        $start_info.Environment['DOTNET_CLI_USE_MSBUILD_SERVER'] = '0'
        $start_info.Environment['MSBUILDDISABLENODEREUSE'] = '1'
        $start_info.Environment['GIT_OPTIONAL_LOCKS'] = '0'
        $process = [Diagnostics.Process]::Start($start_info)
        if ($resource_lock) {
            $resource_lock.owner.child_pid = $process.Id
            $resource_lock.owner.child_start_ticks = $process.StartTime.ToUniversalTime().Ticks
            WriteLockOwner $resource_lock.stream $resource_lock.owner
        }
        $process.WaitForExit()
        if ($process.ExitCode -ne 0) { throw "Process failed with exit code $($process.ExitCode): $command_path" }
    }
    finally {
        # On interrupted waiting keep the lock until our own child has exited; never kill another task's process.
        if ($process -and -not $process.HasExited) { $process.WaitForExit() }
        if ($process) { $process.Dispose() }
        if ($resource_lock) { $resource_lock.stream.Dispose() }
        if ($task_lock) { $task_lock.Dispose() }
    }
}
