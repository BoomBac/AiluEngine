# Executes current Debug fixtures only; this runner does not build or grant milestone acceptance.
param(
    [Parameter(Mandatory)][string]$ExecutableDirectory,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateSet('All', 'Cpu', 'Native', 'Production', 'Lifetime')][string]$Group = 'All',
    [ValidateSet('Both', 'Debug', 'GBV')][string]$ValidationMode = 'Both',
    [string[]]$Cases = @(),
    [ValidateRange(1, 1000)][int]$Iterations = 12,
    [ValidateRange(30, 3600)][int]$CpuTimeoutSeconds = 90,
    [ValidateRange(30, 3600)][int]$NativeTimeoutSeconds = 180,
    [ValidateRange(180, 3600)][int]$LifetimeTimeoutSeconds = 900,
    [string]$PythonExecutable = 'python'
)
$ErrorActionPreference = 'Stop'
$repo_path = Split-Path -Parent $PSScriptRoot
$known_production_cases = @('BASE-01', 'BASE-02', 'BASE-03', 'BASE-04', 'BASE-05', 'BASE-06', 'BASE-07', 'BASE-08',
    'RG-UAV', 'RESIZE-CHURN', 'FRAME-POOL', 'DESC-RING', 'DESC-BINDLESS', 'DESC-WORKER', 'DESC-IMGUI',
    'STATE-CORRECTNESS', 'STATE-OVERLAY', 'STATE-SUBMIT-FAILURE', 'RG-IMPORT', 'CMD-WORKER', 'CMD-POSTSUBMIT', 'CMD-RESIZE-STOP',
    'FORMAT-LEGACY', 'TEXTURE-POOL', 'TEXTURE-INTEGRATION', 'TEXTURE-CPU', 'BUFFER-READBACK', 'BUFFER-POOL', 'BUFFER-DYNAMIC',
    'VIEW-INTEGRATION', 'VIEW-MIPMAP', 'BIND-INTEGRATION', 'BIND-GRAPHICS-UAV', 'BIND-LIBRARY', 'DEVICE-INTEGRATION',
    'SKY-CUBEMAP', 'COLOR-ONLY', 'RG-CONTRACT', 'BUSINESS-BRIDGE')
if ($PSBoundParameters.ContainsKey('Cases')) {
    if ($Group -ne 'Production' -or -not $Cases.Count) { throw 'Cases requires Group Production and a nonempty known-case list.' }
    if (@($Cases | Where-Object { $_ -notin $known_production_cases }).Count) { throw 'Cases contains an unknown Production case.' }
    if (@($Cases | ForEach-Object { $_.ToUpperInvariant() } | Select-Object -Unique).Count -ne $Cases.Count) { throw 'Cases contains duplicate names.' }
}
$output_path = [IO.Path]::GetFullPath($OutputDirectory).TrimEnd('\', '/')
$artifact_root = [IO.Path]::GetFullPath('F:\AiluEngine\TestArtifacts\')
if (-not ($output_path + '\').StartsWith($artifact_root, [StringComparison]::OrdinalIgnoreCase)) { throw 'Use an F: test artifact directory.' }
if (Test-Path -LiteralPath $output_path) { throw 'Use a fresh output directory; existing evidence is never overwritten.' }
$exe_path = (Resolve-Path -LiteralPath $ExecutableDirectory).Path
New-Item -ItemType Directory -Path $output_path | Out-Null
$engine_path = Join-Path $exe_path 'Engine_d.dll'
$runs = New-Object System.Collections.Generic.List[object]
$modes = if ($ValidationMode -eq 'Both') { @('Debug', 'GBV') } else { @($ValidationMode) }
$shell_path = (Get-Process -Id $PID).Path
$python_command = Get-Command $PythonExecutable -ErrorAction SilentlyContinue
$python_path = if ($python_command) { $python_command.Source } else { $null }
$old_temp = $env:TEMP
$old_tmp = $env:TMP
$old_pycache = $env:PYTHONPYCACHEPREFIX
$temp_path = Join-Path $output_path 'temp'
New-Item -ItemType Directory -Path $temp_path | Out-Null
$env:TEMP = $env:TMP = $temp_path
$env:PYTHONPYCACHEPREFIX = Join-Path $temp_path 'pycache'

function GetDigest([string]$Path) {
    if (Test-Path -LiteralPath $Path -PathType Leaf) { return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash }
    return $null
}

function SaveSummary {
    $failed = @($runs | Where-Object { $_.Status -in @('FAIL', 'MISSING', 'TIMEOUT', 'LAUNCH_FAILED', 'EVIDENCE_INVALID') })
    $review = @($runs | Where-Object { $_.Status -ne 'PASS' -or $_.ReviewRequired })
    [ordered]@{
        Status = if ($failed.Count) { 'FAILED' } elseif ($review.Count) { 'COMPLETED_REVIEW_REQUIRED' } else { 'SELECTED_RUNTIME_CHECKS_PASSED' }
        MilestoneAcceptance = 'NOT_GRANTED_BY_RUNNER'
        Group = $Group; ValidationMode = $ValidationMode; RequestedCases = @($Cases); ExecutableDirectory = $exe_path
        EngineSHA256 = GetDigest $engine_path; OutputDirectory = $output_path
        UpdatedUTC = [DateTime]::UtcNow.ToString('o'); Runs = @($runs.ToArray())
        NotRequestedGroups = @(@('Cpu', 'Native', 'Production', 'Lifetime') | Where-Object { $Group -ne 'All' -and $_ -ne $Group })
        SeparateAcceptance = @('Actual Editor/render-frame validation and restoration', 'Legacy Shader/Material/Scene fixture and cooked Player natural exit',
            'Clean isolated build and real reflection regeneration', 'Standalone compilation of each public header',
            'PIX/RenderDoc capture and SHA-bound replay', 'Supported-hardware ASBuild/DispatchRays synchronization',
            'SDKs: inspect actual configuration; unavailable/unconfigured is not PASS', 'M0 golden evidence and D036 deferred performance results')
        HistoricalBoundaries = @('D033: LIFE100k Debug + LIFE10k GBV; historical long-GBV FAIL retained',
            'D084/D090 release earlier milestones only', 'D101 allows automation capture, not transport-only acceptance',
            'M14 Cloud quality FAIL and absent historical raw evidence remain recorded')
    } | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath (Join-Path $output_path 'closure-summary.json') -Encoding utf8
}

function InvokeStep([string]$Name, [string]$Program, [string[]]$Arguments, [string]$Directory, [int]$Timeout) {
    New-Item -ItemType Directory -Path $Directory -Force | Out-Null
    $row = [ordered]@{
        Name = $Name; Program = $Program; Arguments = @($Arguments); WorkingDirectory = $Directory
        ProgramSHA256 = if ($Program) { GetDigest $Program } else { $null }
        EngineSHA256 = GetDigest $engine_path; EngineSHA256After = $null; ExitCode = $null; TimedOut = $false
        Status = 'MISSING'; StartedUTC = [DateTime]::UtcNow.ToString('o'); DurationSeconds = 0
        ResultPath = $null; RuntimeStatus = $null; ReviewRequired = $false; ReviewReason = $null; Error = $null
    }
    $process = $null
    $timer = [Diagnostics.Stopwatch]::StartNew()
    try {
        if (-not $Program -or -not (Test-Path -LiteralPath $Program -PathType Leaf)) { throw 'Executable is missing.' }
        # Windows paths cannot contain quotes. Quote each argument to retain whitespace; our path arguments have no trailing slash.
        $argument_text = (@($Arguments | ForEach-Object { '"' + $_.Replace('"', '\"') + '"' }) -join ' ')
        $launch = @{
            FilePath = $Program; WorkingDirectory = $Directory; WindowStyle = 'Hidden'; PassThru = $true
            RedirectStandardOutput = (Join-Path $Directory 'closure.stdout.log')
            RedirectStandardError = (Join-Path $Directory 'closure.stderr.log')
        }
        if ($Arguments.Count) { $launch.ArgumentList = $argument_text }
        $process = Start-Process @launch
        $null = $process.Handle
        while (-not $process.WaitForExit(1000)) {
            if ($timer.Elapsed.TotalSeconds -gt $Timeout) { $row.TimedOut = $true; break }
        }
        if ($row.TimedOut) {
            & (Join-Path $env:SystemRoot 'System32/taskkill.exe') /PID $process.Id /T /F *> (Join-Path $Directory 'termination.log')
            $row.Status = 'TIMEOUT'
        } else {
            $process.WaitForExit()
            $row.ExitCode = $process.ExitCode
            $row.Status = if ($null -ne $row.ExitCode -and $row.ExitCode -eq 0) { 'PASS' } else { 'FAIL' }
        }
    } catch {
        $row.Error = $_.Exception.Message
        if ($process) { $row.Status = 'LAUNCH_FAILED' }
    } finally {
        if ($process -and -not $process.HasExited) {
            & (Join-Path $env:SystemRoot 'System32/taskkill.exe') /PID $process.Id /T /F *> (Join-Path $Directory 'termination-finally.log')
        }
        $timer.Stop()
        $row.DurationSeconds = $timer.Elapsed.TotalSeconds
        $row.EngineSHA256After = GetDigest $engine_path
        if ($row.EngineSHA256 -ne $row.EngineSHA256After) { $row.Status = 'EVIDENCE_INVALID'; $row.Error = 'Engine DLL changed during execution.' }
    }
    $item = [pscustomobject]$row
    $runs.Add($item)
    # Send progress to the host without adding strings to this function's returned step object.
    Write-Output ('CLOSURE_STEP=' + $Name + ' STATUS=' + $item.Status + ' EXIT=' + $item.ExitCode +
        ' TIMEOUT=' + $item.TimedOut + ' SECONDS=' + [Math]::Round($item.DurationSeconds, 2)) | Out-Host
    return $item
}

function CheckRuntime($Row, [string]$ResultDirectory, [string]$Mode, [switch]$Production) {
    $Row.ResultPath = Join-Path $ResultDirectory 'result.json'
    try {
        $result = Get-Content -LiteralPath $Row.ResultPath -Raw | ConvertFrom-Json
        $Row.RuntimeStatus = $result.status
        if ($result.status -eq 'BASELINE') { $Row.ReviewRequired = $true; $Row.ReviewReason = 'Historical BASELINE status is not correctness PASS.' }
        elseif ($result.status -ne 'PASS') { throw "Runtime status is $($result.status)." }
        if ($Production) {
            if (-not $result.validation.debug_layer -or $result.validation.errors -ne 0 -or
                $result.validation.gpu_based_validation -ne ($Mode -eq 'GBV') -or -not $result.validation.complete_message_evidence) {
                throw 'Debug/GBV mode, errors or complete native message evidence failed.'
            }
            $inner = Get-Content -LiteralPath (Join-Path $ResultDirectory 'run-summary.json') -Raw | ConvertFrom-Json
            if ($inner.EngineSHA256 -ne $Row.EngineSHA256 -or $inner.TimedOut -or $inner.ExitCode -ne $Row.ExitCode) {
                throw 'Nested runner version/timeout/exit evidence differs.'
            }
        } else {
            if ($result.checks -le 0 -or $result.failures -ne 0 -or $result.runtime_failed -or $result.gbv -ne ($Mode -eq 'GBV')) {
                throw 'Native checks, failure count, runtime failure or validation mode failed.'
            }
            if ($null -ne $result.debug_errors -and $result.debug_errors -ne 0) { throw 'Native Debug errors detected.' }
        }
    } catch {
        $Row.Error = $_.Exception.Message
        if ($Row.Status -eq 'PASS') { $Row.Status = 'EVIDENCE_INVALID' }
    }
}

function RunAnalyzer([string]$Name, [string]$Script, [string]$ResultDirectory, [string]$Directory) {
    $row = InvokeStep ($Name + '-analysis') $python_path @('-B', (Join-Path $PSScriptRoot $Script), $ResultDirectory) $Directory 90
    return $row
}

try {
    if ($Group -in @('All', 'Cpu')) {
        $static_dir = Join-Path $output_path 'cpu/public-headers'
        $null = InvokeStep 'public-header-dependencies' $python_path @('-B', (Join-Path $PSScriptRoot 'CheckRhiPublicHeaders.py')) $static_dir $CpuTimeoutSeconds
        $null = InvokeStep 'packet-type-coverage' $shell_path @('-NoProfile', '-File', (Join-Path $PSScriptRoot 'CheckGfxCommandCoverage.ps1')) `
            (Join-Path $output_path 'cpu/packet-type-coverage') $CpuTimeoutSeconds
        $cpu_cases = @(
            @{Name='buffer-hash'; Target='RhiResourcePoolSmoke'; Arguments=@('buffer-hash')},
            @{Name='buffer-pool'; Target='RhiResourcePoolSmoke'; Arguments=@('buffer-pool')},
            @{Name='texture-pool'; Target='RhiResourcePoolSmoke'; Arguments=@('texture-pool')}
        )
        foreach ($name in @('DescriptorLifetimeModelSmoke', 'GfxCommandLifetimeSmoke', 'RhiFormatTypesSmoke', 'RhiLegacyFormatSmoke',
            'RhiSamplerTypesSmoke', 'RhiTextureTypesSmoke', 'RhiBufferTypesSmoke', 'RhiBufferLegacySmoke', 'RhiViewTypesSmoke',
            'RhiBindingTypesSmoke', 'RhiPipelineTypesSmoke', 'RhiPipelineLegacySmoke', 'RhiCommandTypesSmoke', 'RhiStateMappingSmoke',
            'RhiDeviceCapsSmoke', 'PsoKeySmoke', 'PsoRecipeSmoke', 'PsoRuntimeLifecycleSmoke')) {
            $cpu_cases += @{Name=$name; Target=$name; Arguments=@()}
        }
        $cpu_cases += @{Name='PsoKeySmokeReverse'; Target='PsoKeySmoke'; Arguments=@('--reverse')}
        $cpu_cases += @{Name='PsoRecipeCacheSmoke'; Target='PsoRecipeCacheSmoke'; Arguments=@((Join-Path $output_path 'cpu/PsoRecipeCacheSmoke/cache'))}
        $cpu_cases += @{Name='RhiTextureCreationLifetimeSmoke'; Target='RhiTextureCreationLifetimeSmoke';
            Arguments=@('--output', (Join-Path $output_path 'cpu/RhiTextureCreationLifetimeSmoke/output'))}
        foreach ($case in $cpu_cases) {
            $null = InvokeStep $case.Name (Join-Path $exe_path ($case.Target + '.exe')) $case.Arguments `
                (Join-Path $output_path ('cpu/' + $case.Name)) $CpuTimeoutSeconds
            SaveSummary
        }
    }
    if ($Group -in @('All', 'Native')) {
        foreach ($mode in $modes) {
            foreach ($name in @('RhiFormatDx12Smoke', 'RhiSamplerDx12Smoke', 'RhiTextureDx12Smoke', 'RhiBufferDx12Smoke',
                'RhiViewDx12Smoke', 'RhiPipelineNativeSmoke', 'RhiCommandSyncNativeSmoke', 'D3DDebugMessageCaptureSmoke')) {
                $directory = Join-Path $output_path ('native/' + $mode + '/' + $name)
                $result_dir = Join-Path $directory 'output'
                $arguments = @('--output', $result_dir)
                if ($name -eq 'RhiSamplerDx12Smoke') { $arguments += @('--shader', (Join-Path $PSScriptRoot 'RhiSamplerDx12Smoke.hlsl')) }
                if ($mode -eq 'GBV') { $arguments += '--gbv' }
                $row = InvokeStep ($name + '-' + $mode) (Join-Path $exe_path ($name + '.exe')) $arguments $directory $NativeTimeoutSeconds
                CheckRuntime $row $result_dir $mode
                SaveSummary
            }
        }
    }
    if ($Group -in @('All', 'Production', 'Lifetime')) {
        $production_cases = @()
        if ($Group -in @('All', 'Production')) {
            $production_cases = @($known_production_cases | Where-Object { -not $Cases.Count -or $_ -in $Cases })
        }
        if ($Group -in @('All', 'Lifetime')) { $production_cases += @('STATE-LIFETIME', 'RG-STATIC') }
        $special_analyzers = @{
            'STATE-CORRECTNESS'='AnalyzeRhiStateCorrectness.py'; 'STATE-LIFETIME'='AnalyzeRhiStateLifetime.py'; 'STATE-OVERLAY'='AnalyzeRhiStateOverlay.py'
            'STATE-SUBMIT-FAILURE'='AnalyzeRhiStateOverlay.py'
            'BIND-INTEGRATION'='AnalyzeRhiBinding.py'; 'BIND-GRAPHICS-UAV'='AnalyzeRhiGraphicsUav.py'; 'BIND-LIBRARY'='AnalyzeRhiBindingLibrary.py'
        }
        $general_cases = @('BASE-01','BASE-02','BASE-03','BASE-04','BASE-05','BASE-06','BASE-07','BASE-08', 'RG-UAV','RESIZE-CHURN','FRAME-POOL',
            'DESC-RING','DESC-BINDLESS','DESC-WORKER','DESC-IMGUI','RG-IMPORT','CMD-WORKER','CMD-POSTSUBMIT','CMD-RESIZE-STOP',
            'FORMAT-LEGACY','TEXTURE-POOL','TEXTURE-INTEGRATION','TEXTURE-CPU')
        foreach ($mode in $modes) {
            foreach ($case in $production_cases) {
                $count = $Iterations
                if ($case -in @('BASE-02','BASE-03','BASE-04','BASE-05')) { $count = 1 }
                if ($case -in @('BASE-06','BASE-07')) { $count = 1000 }
                if ($case -eq 'STATE-LIFETIME') { $count = if ($mode -eq 'GBV') { 10000 } else { 100000 } }
                if ($case -eq 'RG-STATIC') { $count = 1000 }
                $directory = Join-Path $output_path ('production/' + $mode + '/' + $case)
                $result_dir = Join-Path $directory 'output'
                $arguments = @('-NoProfile', '-File', (Join-Path $PSScriptRoot 'RunRhiValidation.ps1'),
                    '-Executable', (Join-Path $exe_path 'RhiValidation.exe'), '-OutputDirectory', $result_dir,
                    '-Case', $case, '-Iterations', [string]$count, '-Warmup', '30')
                if ($mode -eq 'GBV') { $arguments += '-EnableGBV' }
                $timeout = 240
                if ($case -eq 'STATE-LIFETIME') { $arguments += @('-TimeoutSeconds', [string]$LifetimeTimeoutSeconds); $timeout = $LifetimeTimeoutSeconds + 60 }
                $row = InvokeStep ($case + '-' + $mode) $shell_path $arguments $directory $timeout
                CheckRuntime $row $result_dir $mode -Production
                if ($special_analyzers.ContainsKey($case)) {
                    $null = RunAnalyzer ($case + '-' + $mode) $special_analyzers[$case] $result_dir (Join-Path $directory 'independent-analysis')
                } elseif ($case -in $general_cases) {
                    $null = RunAnalyzer ($case + '-' + $mode) 'AnalyzeRhiValidation.py' $result_dir (Join-Path $directory 'independent-analysis')
                } else {
                    # Existing M9/M13/M14 aggregators have fixed milestone paths/version contracts; do not counterfeit their evidence layout.
                    $row.ReviewRequired = $true
                    $row.ReviewReason = 'Case-specific CSV/pixel/counter evidence needs independent review; no generic analyzer was substituted.'
                }
                SaveSummary
            }
        }
    }
} finally {
    $env:TEMP = $old_temp
    $env:TMP = $old_tmp
    $env:PYTHONPYCACHEPREFIX = $old_pycache
    SaveSummary
}
$failures = @($runs | Where-Object { $_.Status -in @('FAIL', 'MISSING', 'TIMEOUT', 'LAUNCH_FAILED', 'EVIDENCE_INVALID') })
Write-Output ('CLOSURE_GROUP=' + $Group + ' RUNS=' + $runs.Count + ' FAILURES=' + $failures.Count + ' SUMMARY=' + (Join-Path $output_path 'closure-summary.json'))
if ($failures.Count) { exit 1 }
exit 0
