#requires -Version 7.2
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $ailu_build,
    [Parameter(Mandatory)][string] $package,
    [string] $output_directory = (Join-Path 'F:/AiluEngine/TestArtifacts/player-delivery-authoring/m2' ('cli-' +
        [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' + [guid]::NewGuid().ToString('N').Substring(0, 8)))
)

$ErrorActionPreference = 'Stop'
$ailu_build = (Resolve-Path -LiteralPath $ailu_build).Path
$package = (Resolve-Path -LiteralPath $package).Path
$output_directory = [IO.Path]::GetFullPath($output_directory)
if (-not $output_directory.StartsWith('F:\AiluEngine\TestArtifacts\', [StringComparison]::OrdinalIgnoreCase)) {
    throw 'Evidence must remain below F:/AiluEngine/TestArtifacts.'
}
if (Test-Path -LiteralPath $output_directory) { throw 'Evidence directory must be new.' }
$null = New-Item -ItemType Directory -Path $output_directory
$fixture = Join-Path $output_directory 'package'
Copy-Item -LiteralPath $package -Destination $fixture -Recurse
if (-not (Test-Path -LiteralPath (Join-Path $fixture 'BuildInfo.json'))) { throw 'Package fixture was not copied correctly.' }
$checks = [Collections.Generic.List[object]]::new()
$processes = [Collections.Generic.List[object]]::new()
$original_acl = $null
$alias_path = Join-Path $output_directory 'report-alias'
$failure = $null

function Check([bool] $condition, [string] $name) {
    $checks.Add([ordered]@{ name = $name; passed = $condition })
    if (-not $condition) { throw "FAIL: $name" }
}

function Snapshot([string] $directory) {
    $files = [ordered]@{}
    foreach ($file in Get-ChildItem -LiteralPath $directory -Recurse -File -Force | Sort-Object FullName) {
        $files[[IO.Path]::GetRelativePath($directory, $file.FullName)] = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
    }
    return ($files | ConvertTo-Json -Depth 4 -Compress)
}

function IsInside([string] $directory, [string] $path) {
    $relative = [IO.Path]::GetRelativePath([IO.Path]::GetFullPath($directory), [IO.Path]::GetFullPath($path))
    return -not [IO.Path]::IsPathRooted($relative) -and $relative -ne '..' -and -not $relative.StartsWith('..\')
}

function Verify([string] $name, [string[]] $extra_arguments, [int] $expected_exit) {
    $start_info = [Diagnostics.ProcessStartInfo]::new()
    $start_info.FileName = $ailu_build
    foreach ($argument in @('verify', '--package', $fixture) + $extra_arguments) { $start_info.ArgumentList.Add($argument) }
    # Running from inside the package exposes accidental LogMgr/report writes that an external cwd would conceal.
    $start_info.WorkingDirectory = $fixture
    $start_info.UseShellExecute = $false
    $start_info.CreateNoWindow = $true
    $start_info.RedirectStandardOutput = $true
    $start_info.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($start_info)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(60000)) {
            $process.Kill($true)
            $process.WaitForExit()
            throw "Static Verify timed out: $name"
        }
        $captured = [ordered]@{ name = $name; exit_code = $process.ExitCode;
            stdout = $stdout.GetAwaiter().GetResult(); stderr = $stderr.GetAwaiter().GetResult() }
        $captured | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $output_directory "$name-process.json") -Encoding utf8
        $processes.Add([ordered]@{ name = $name; exit_code = $process.ExitCode })
        Check ($process.ExitCode -eq $expected_exit) "$name returns the expected exit code"
        $finished_text = @($captured.stdout -split '\r?\n' | Where-Object { $_.StartsWith('AILUBUILD_EVENT:') } |
            ForEach-Object { $_.Substring('AILUBUILD_EVENT:'.Length) } | ForEach-Object { $_ | ConvertFrom-Json -Depth 16 } |
            Where-Object { $_.kind -eq 'finished' } | Select-Object -Last 1)
        if ($expected_exit -eq 0 -or $expected_exit -eq 4) {
            Check ($finished_text.Count -eq 1) "$name emits a compatible finished event"
            $finished = $finished_text[0]
            Check ($finished.verification.runtime -eq 'not_run') "$name finished event explicitly leaves runtime unverified"
            Check (-not (IsInside $fixture $finished.report)) "$name report is outside the package"
            $report = Get-Content -Raw -LiteralPath $finished.report | ConvertFrom-Json -Depth 24
            Check ($report.schema -eq 1 -and $report.exitCode -eq $expected_exit) "$name retains schema and exit-code compatibility"
            Check ($report.verification.runtime -eq 'not_run') "$name report never claims ready or first-frame success"
            if ($expected_exit -eq 0) {
                Check ($report.success -and $report.verification.success -and $report.verification.structure -eq 'passed' -and
                    $report.verification.runtimeSuite -eq 'passed' -and $report.verification.staticDependencies -eq 'passed') `
                    "$name reports distinct successful static phases"
                $suite = Get-Content -Raw -LiteralPath (Join-Path $fixture 'RuntimeSuite.json') | ConvertFrom-Json -Depth 20
                Check ([IO.Path]::GetFullPath($report.verification.player) -ieq [IO.Path]::GetFullPath((Join-Path $fixture $suite.player))) `
                    "$name names the exact declared Player rather than an arbitrary executable"
            }
            return $report
        }
        return $null
    }
    finally { $process.Dispose() }
}

try {
    $source_before = Snapshot $package
    $before = Snapshot $fixture
    $null = Verify 'default-report' @() 0
    Check ((Snapshot $fixture) -ceq $before) 'default report and logs do not change the package even when cwd is the package'

    foreach ($relative in @('BuildInfo.json', 'Data/manifest.json', 'Player.exe', 'new-report.json')) {
        $name = 'unsafe-' + $relative.Replace('/', '-').Replace('.', '-')
        $path = Join-Path $fixture $relative
        $null = Verify $name @('--report', $path) 2
        Check ((Snapshot $fixture) -ceq $before) "$name is rejected before altering payloads or creating report files"
    }

    $hardlink_path = Join-Path $output_directory 'report-hardlink.json'
    $null = New-Item -ItemType HardLink -Path $hardlink_path -Target (Join-Path $fixture 'BuildInfo.json')
    $null = Verify 'hardlink-report' @('--report', $hardlink_path) 2
    Check ((Snapshot $fixture) -ceq $before) 'an outside hardlink cannot overwrite package metadata'

    $log_hardlink_directory = Join-Path $output_directory 'log-hardlink'
    $null = New-Item -ItemType Directory -Path $log_hardlink_directory
    $log_hardlink = Join-Path $log_hardlink_directory 'FileAppender_log.txt'
    $log_safe_report = Join-Path $log_hardlink_directory 'safe.json'
    $null = New-Item -ItemType HardLink -Path $log_hardlink -Target (Join-Path $fixture 'BuildInfo.json')
    $null = Verify 'hardlink-derived-log' @('--report', $log_safe_report) 2
    Check ((Snapshot $fixture) -ceq $before) 'an outside derived log hardlink cannot truncate package metadata'
    Check (-not (Test-Path -LiteralPath $log_safe_report)) 'unsafe derived logging is rejected before creating its otherwise safe report'

    $null = New-Item -ItemType Junction -Path $alias_path -Target $fixture
    $null = Verify 'junction-report' @('--report', (Join-Path $alias_path 'BuildInfo.json')) 2
    Check ((Snapshot $fixture) -ceq $before) 'an outside parent junction cannot redirect report output into the package'
    [IO.Directory]::Delete($alias_path)

    $manifest = Get-Content -Raw -LiteralPath (Join-Path $fixture 'Data/manifest.json') | ConvertFrom-Json -Depth 24
    $scene = @($manifest.assets | Where-Object { $_.guid -eq $manifest.startupSceneGuid })[0]
    $scene_path = Join-Path (Join-Path $fixture 'Data') $scene.payload
    $scene_bytes = [IO.File]::ReadAllBytes($scene_path)
    [IO.File]::WriteAllText($scene_path, 'corrupt payload fixture')
    $changed = Snapshot $fixture
    $failed_report = Verify 'damaged-payload' @('--report', (Join-Path $output_directory 'failed-report.json')) 4
    Check (-not $failed_report.success -and -not $failed_report.verification.success) 'damaged payload is a static failure'
    Check ((Snapshot $fixture) -ceq $changed) 'failed Verify preserves the exact damaged bytes for diagnosis'
    [IO.File]::WriteAllBytes($scene_path, $scene_bytes)
    $null = Verify 'restored-payload' @('--report', (Join-Path $output_directory 'restored-report.json')) 0

    # This affects only a newly copied artifact directory and is restored in finally, including on validation failure.
    $original_acl = Get-Acl -LiteralPath $fixture
    $readonly_acl = Get-Acl -LiteralPath $fixture
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent().User
    $rights = [Security.AccessControl.FileSystemRights]::Write -bor [Security.AccessControl.FileSystemRights]::Delete -bor
        [Security.AccessControl.FileSystemRights]::DeleteSubdirectoriesAndFiles
    $inheritance = [Security.AccessControl.InheritanceFlags]::ContainerInherit -bor [Security.AccessControl.InheritanceFlags]::ObjectInherit
    $deny = [Security.AccessControl.FileSystemAccessRule]::new($identity, $rights, $inheritance,
        [Security.AccessControl.PropagationFlags]::None, [Security.AccessControl.AccessControlType]::Deny)
    $readonly_acl.AddAccessRule($deny)
    Set-Acl -LiteralPath $fixture -AclObject $readonly_acl
    $write_denied = $false
    try { [IO.File]::WriteAllText((Join-Path $fixture 'write-probe.txt'), 'must not be writable') }
    catch [UnauthorizedAccessException] { $write_denied = $true }
    Check $write_denied 'fixture directory is actually non-writable for the validating user'
    $readonly_before = Snapshot $fixture
    $null = Verify 'readonly-package' @() 0
    Check ((Snapshot $fixture) -ceq $readonly_before) 'a truly read-only package verifies without changing any package byte'
    Check ((Snapshot $package) -ceq $source_before) 'original delivered package remains byte-for-byte unchanged'
}
catch { $failure = $_.Exception.Message }
finally {
    if ($null -ne $original_acl) {
        try { Set-Acl -LiteralPath $fixture -AclObject $original_acl }
        catch { $failure = 'Could not restore fixture ACL: ' + $_.Exception.Message }
    }
    if (Test-Path -LiteralPath $alias_path) {
        if (([IO.File]::GetAttributes($alias_path) -band [IO.FileAttributes]::ReparsePoint) -ne 0) { [IO.Directory]::Delete($alias_path) }
    }
    [ordered]@{ schema = 1; passed = ($null -eq $failure); failure = $failure; checks = $checks.ToArray(); processes = $processes.ToArray();
        scope = 'Static Verify, exact Player, outside reports, canonical/hardlink boundaries and restored read-only ACL; no Player execution' } |
        ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $output_directory 'report.json') -Encoding utf8
}
if ($null -ne $failure) { throw $failure }
Write-Output "PackageVerificationCliValidation PASS ($($checks.Count) checks): $output_directory"
