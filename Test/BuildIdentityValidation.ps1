#requires -Version 7.2
[CmdletBinding()]
param(
    [string] $artifact_root,
    [string] $engine,
    [string] $editor,
    [string] $player,
    [string] $ailu_build,
    [ValidateSet('debug', 'release', 'relwithdebinfo', 'minsizerel')][string] $configuration = 'debug',
    [switch] $run_cli,
    [string] $output_directory
)

$ErrorActionPreference = 'Stop'

function ReadPeBuildIdentity([string] $binary_path) {
    if (-not ('Ailu.BuildIdentityValidation.PeResources' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;
namespace Ailu.BuildIdentityValidation {
    public static class PeResources {
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr LoadLibraryExW(string path, IntPtr file, uint flags);
        [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
        private static extern IntPtr FindResourceW(IntPtr module, string name, IntPtr type);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern uint SizeofResource(IntPtr module, IntPtr resource);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr LoadResource(IntPtr module, IntPtr resource);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern IntPtr LockResource(IntPtr resource);
        [DllImport("kernel32.dll", SetLastError = true)]
        private static extern bool FreeLibrary(IntPtr module);
        public static string Read(string path) {
            // DATAFILE | IMAGE_RESOURCE: read PE resources without resolving imports or executing DllMain.
            IntPtr module = LoadLibraryExW(path, IntPtr.Zero, 0x00000002u | 0x00000020u);
            if (module == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "LoadLibraryExW failed");
            try {
                IntPtr resource = FindResourceW(module, "AILU_BUILD_IDENTITY", new IntPtr(10));
                if (resource == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "Identity RCDATA is missing");
                uint size = SizeofResource(module, resource);
                if (size == 0 || size > 16u * 1024u * 1024u) throw new InvalidOperationException("Invalid identity resource size");
                IntPtr loaded = LoadResource(module, resource);
                if (loaded == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "LoadResource failed");
                IntPtr data = LockResource(loaded);
                if (data == IntPtr.Zero) throw new Win32Exception(Marshal.GetLastWin32Error(), "LockResource failed");
                byte[] bytes = new byte[checked((int)size)];
                Marshal.Copy(data, bytes, 0, bytes.Length);
                return new UTF8Encoding(false, true).GetString(bytes).TrimEnd('\0');
            } finally { FreeLibrary(module); }
        }
    }
}
'@
    }
    $resolved_path = (Resolve-Path -LiteralPath $binary_path).Path
    return ([Ailu.BuildIdentityValidation.PeResources]::Read($resolved_path) | ConvertFrom-Json -Depth 32)
}

function InvokeVersionQuery([string] $binary_path, [string] $argument, [string] $working_directory) {
    $start_info = [Diagnostics.ProcessStartInfo]::new()
    $start_info.FileName = $binary_path
    $start_info.ArgumentList.Add($argument)
    $start_info.WorkingDirectory = $working_directory
    $start_info.UseShellExecute = $false
    $start_info.CreateNoWindow = $true
    $start_info.RedirectStandardOutput = $true
    $start_info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::new()
    $process.StartInfo = $start_info
    try {
        if (-not $process.Start()) { throw "Failed to start $binary_path $argument" }
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(30000)) {
            $process.Kill($true)
            $process.WaitForExit()
            throw "Version query timed out: $binary_path $argument"
        }
        return [ordered]@{ exit_code = $process.ExitCode; stdout = $stdout.GetAwaiter().GetResult(); stderr = $stderr.GetAwaiter().GetResult() }
    }
    finally { $process.Dispose() }
}

function IdentityText($identity) { return ($identity | ConvertTo-Json -Depth 32 -Compress) }

# Dot-source to reuse the static reader without running validation or opening an executable.
if ($MyInvocation.InvocationName -eq '.') { return }

if ($artifact_root) {
    $artifact_root = [IO.Path]::GetFullPath($artifact_root)
    $engine_name = if ($configuration -eq 'debug') { 'Engine_d.dll' } else { 'Engine.dll' }
    if (-not $engine) { $engine = Join-Path $artifact_root "out/engine/lib/x64/$configuration/$engine_name" }
    if (-not $editor) { $editor = Join-Path $artifact_root "out/editor/bin/x64/$configuration/Editor.exe" }
    if (-not $player) { $player = Join-Path $artifact_root "player/out/player/bin/x64/$configuration/Player.exe" }
    if (-not $ailu_build) { $ailu_build = Join-Path $artifact_root "out/test/bin/x64/$configuration/AiluBuild.exe" }
}
if (-not $engine -or -not $editor -or -not $player -or -not $ailu_build) {
    throw 'Supply -artifact_root or explicit -engine, -editor, -player and -ailu_build paths.'
}
if (-not $output_directory) {
    $run_id = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ') + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8)
    $output_directory = "F:/AiluEngine/TestArtifacts/player-delivery-authoring/m0/$run_id"
}
$output_directory = [IO.Path]::GetFullPath($output_directory)
$evidence_root = [IO.Path]::GetFullPath('F:/AiluEngine/TestArtifacts') + [IO.Path]::DirectorySeparatorChar
if (-not $output_directory.StartsWith($evidence_root, [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Validation output must be a task-specific directory under F:/AiluEngine/TestArtifacts.'
}
if (Test-Path -LiteralPath $output_directory) { throw 'Output directory already exists; choose a fresh run directory.' }
$null = New-Item -ItemType Directory -Path $output_directory

$results = [Collections.Generic.List[object]]::new()
$identities = @{}
$paths = [ordered]@{ Engine = $engine; Editor = $editor; Player = $player; AiluBuild = $ailu_build }
foreach ($entry in $paths.GetEnumerator()) {
    $result = [ordered]@{ component = $entry.Key; path = [IO.Path]::GetFullPath($entry.Value); static = 'FAIL'; cli = 'NOT_RUN'; error = $null }
    try {
        $identity = ReadPeBuildIdentity $result.path
        foreach ($field in @('component', 'productVersion', 'sourceRevision', 'sourceDirty', 'architecture', 'configuration', 'compiler', 'buildOptions', 'buildId')) {
            if (-not $identity.PSObject.Properties[$field] -or -not ($identity.$field -is [string]) -or $identity.$field.Length -eq 0) {
                throw "Missing or empty identity field: $field"
            }
        }
        if ($identity.schema -ne 1 -or $identity.component -cne $entry.Key) { throw 'Unexpected identity schema or component.' }
        if ($identity.configuration -ine $configuration) { throw 'Unexpected build configuration.' }
        if ($identity.sourceDirty -notin @('true', 'false', 'unknown')) { throw 'Unexpected sourceDirty value.' }
        if ($identity.sourceRevision -ne 'unknown' -and $identity.sourceRevision -notmatch '^[0-9a-f]{40,64}$') { throw 'Invalid sourceRevision.' }
        if ($identity.buildId -notmatch '^[0-9a-f]{64}$') { throw 'Invalid identity buildId.' }
        foreach ($field in @('productVersion', 'architecture', 'configuration', 'compiler', 'buildOptions')) {
            if ($identity.requiredEngine.$field -cne $identity.$field) { throw "Missing or inconsistent requiredEngine.$field" }
        }
        $version = [Diagnostics.FileVersionInfo]::GetVersionInfo($result.path)
        if ($version.ProductVersion -cne $identity.productVersion -or $version.FileVersion -cne $identity.productVersion) {
            throw 'VERSIONINFO ProductVersion/FileVersion differs from the embedded component identity.'
        }
        if ($identity.productVersion -notmatch '^(\d+)\.(\d+)\.(\d+)(?:-[0-9A-Za-z.-]+)?$') { throw 'Invalid product version.' }
        $major = [int]$Matches[1]; $minor = [int]$Matches[2]; $patch = [int]$Matches[3]
        if ($version.FileMajorPart -ne $major -or $version.FileMinorPart -ne $minor -or $version.FileBuildPart -ne $patch -or
            $version.FilePrivatePart -ne 0 -or $version.ProductMajorPart -ne $major -or $version.ProductMinorPart -ne $minor -or
            $version.ProductBuildPart -ne $patch -or $version.ProductPrivatePart -ne 0) { throw 'Numeric VERSIONINFO differs from product version.' }
        $identities[$entry.Key] = $identity
        $identity | ConvertTo-Json -Depth 32 | Set-Content -LiteralPath (Join-Path $output_directory "$($entry.Key).identity.json") -Encoding utf8
        $result.sha256 = (Get-FileHash -LiteralPath $result.path -Algorithm SHA256).Hash.ToLowerInvariant()
        $result.product_version = $identity.productVersion
        $result.build_id = $identity.buildId
        $result.static = 'PASS'
    }
    catch { $result.error = $_.Exception.Message }
    $results.Add($result)
}

if ($run_cli) {
    foreach ($result in $results | Where-Object { $_.component -ne 'Engine' -and $_.static -eq 'PASS' }) {
        $result.cli = 'FAIL'
        try {
            foreach ($argument in @('--version-json', '--version')) {
                $query = InvokeVersionQuery $result.path $argument $output_directory
                $query | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath (Join-Path $output_directory "$($result.component)$argument.json") -Encoding utf8
                if ($query.exit_code -ne 0 -or $query.stderr.Length -ne 0) { throw "$argument failed: exit=$($query.exit_code), stderr=$($query.stderr)" }
                if ($argument -eq '--version-json') {
                    $envelope = $query.stdout | ConvertFrom-Json -Depth 32
                    if ((IdentityText $envelope.componentIdentity) -cne (IdentityText $identities[$result.component])) {
                        throw 'CLI identity differs from the executable static resource.'
                    }
                    if (-not $identities.ContainsKey('Engine') -or (IdentityText $envelope.engineIdentity) -cne (IdentityText $identities.Engine)) {
                        throw 'CLI loaded Engine identity differs from the specified Engine static resource.'
                    }
                }
                elseif (-not $query.stdout.Contains($identities[$result.component].productVersion) -or -not $query.stdout.Contains('Loaded Engine')) {
                    throw 'Human-readable version query lacks the product version or loaded Engine identity.'
                }
            }
            $result.cli = 'PASS'
        }
        catch { $result.error = $_.Exception.Message }
    }
}
$passed = @($results | Where-Object { $_.static -ne 'PASS' -or ($run_cli -and $_.component -ne 'Engine' -and $_.cli -ne 'PASS') }).Count -eq 0
$report = [ordered]@{
    schema = 1; passed = $passed; utc = [DateTime]::UtcNow.ToString('o'); configuration = $configuration; cli_requested = [bool]$run_cli
    static_loader = 'LoadLibraryExW(DATAFILE|IMAGE_RESOURCE), AILU_BUILD_IDENTITY/RT_RCDATA; no import resolution or DllMain'
    results = $results.ToArray()
}
$report | ConvertTo-Json -Depth 32 | Set-Content -LiteralPath (Join-Path $output_directory 'report.json') -Encoding utf8
$results | ForEach-Object { [pscustomobject] $_ } | Format-Table component, static, cli, error -AutoSize
Write-Output "Evidence: $output_directory"
if (-not $passed) { throw 'Build identity validation failed; see report.json.' }
