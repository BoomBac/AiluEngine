#requires -Version 7.2
param([Parameter(Mandatory)][string] $tool_dll,[Parameter(Mandatory)][string] $build_tool,
    [Parameter(Mandatory)][string] $package,[Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference='Stop'
if(Test-Path $evidence_root){throw 'Choose fresh M4 evidence'}
$null=New-Item -ItemType Directory -Path $evidence_root
$checks=[Collections.Generic.List[object]]::new();$result='FAIL'
function Check([bool] $value,[string] $name){$checks.Add(@{name=$name;passed=$value});if(-not $value){throw $name}}
function Run([string] $name,[string[]] $arguments,[int] $expected=0){
    $start=[Diagnostics.ProcessStartInfo]::new('dotnet');$start.UseShellExecute=$false;$start.WorkingDirectory=$evidence_root
    $start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true;$start.ArgumentList.Add($tool_dll)
    foreach($arg in $arguments){$start.ArgumentList.Add($arg)}
    $p=[Diagnostics.Process]::Start($start);$stdout=$p.StandardOutput.ReadToEndAsync();$stderr=$p.StandardError.ReadToEndAsync();$p.WaitForExit()
    [IO.File]::WriteAllText((Join-Path $evidence_root ($name+'.stdout.log')),$stdout.GetAwaiter().GetResult())
    [IO.File]::WriteAllText((Join-Path $evidence_root ($name+'.stderr.log')),$stderr.GetAwaiter().GetResult())
    $code=$p.ExitCode;$p.Dispose();$checks.Add(@{name=$name;arguments=$arguments;exit_code=$code;expected=$expected;passed=($code -eq $expected)})
    if($code -ne $expected){throw "$name expected $expected got $code"}
}
function SaveJson($value,[string] $path){$null=New-Item -ItemType Directory -Path (Split-Path $path -Parent) -Force;$value | ConvertTo-Json -Depth 30 | Set-Content $path}
$hashes=@{};Get-ChildItem $package -Recurse -File | ForEach-Object {$hashes[$_.FullName]=(Get-FileHash $_.FullName).Hash}
try {
    $zip=Join-Path $evidence_root 'portable 包.zip'
    Run 'archive' @('archive',$package,$build_tool,$zip)
    $zip_hash=(Get-FileHash $zip).Hash
    Run 'existing-archive-refused' @('archive',$package,$build_tool,$zip) 2
    Check ((Get-FileHash $zip).Hash -eq $zip_hash) 'existing archive cannot be overwritten'
    $archive=[IO.Compression.ZipFile]::OpenRead($zip)
    try {
        Check ($null -eq $archive.GetEntry('stage-plan.json') -and $null -eq $archive.GetEntry('FileAppender_log.txt')) 'archive excludes machine source-path staging metadata and local logs'
        $reader=[IO.StreamReader]::new($archive.GetEntry('.ailu-release-inventory.json').Open());$inventory=$reader.ReadToEnd() | ConvertFrom-Json;$reader.Dispose()
        foreach($file in $inventory.files){$entry=$archive.GetEntry($file.path);$stream=$entry.Open();try{$sha=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream))}finally{$stream.Dispose()};if($sha -ne $file.sha256 -or $entry.Length -ne $file.bytes){throw 'Archive inventory mismatch'}}
        Check ($inventory.files.Count -gt 250) 'every archived payload matches independent SHA256 and bytes'
    } finally {$archive.Dispose()}
    $target=Join-Path $evidence_root '安装 with spaces'
    Run 'install' @('install',$package,$build_tool,$target,(Join-Path $evidence_root 'install.json'))
    Check (Test-Path (Join-Path $target '.ailu-install-owner.json')) 'fresh installation has owner marker'
    $identity=[Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes([IO.Path]::GetFullPath($target).TrimEnd('\','/').ToUpperInvariant())))
    $mutex=[Threading.Mutex]::new($false,('Local\Ailu.ReleaseTools.Install.'+$identity))
    if(-not $mutex.WaitOne(0)){throw 'Cannot acquire test mutex'}
    $before=(Get-FileHash (Join-Path $target '.ailu-install-owner.json')).Hash
    try {
        Run 'concurrent-install-refused' @('install',$package,$build_tool,$target,(Join-Path $evidence_root 'busy-install.json')) 2
        Run 'concurrent-uninstall-refused' @('uninstall',$target,(Join-Path $evidence_root 'busy-uninstall.json')) 2
    } finally {$mutex.ReleaseMutex();$mutex.Dispose()}
    Check ((Get-FileHash (Join-Path $target '.ailu-install-owner.json')).Hash -eq $before -and
        (Get-Content (Join-Path $evidence_root 'concurrent-install-refused.stderr.log') -Raw).Contains('INSTALL_BUSY') -and
        (Get-Content (Join-Path $evidence_root 'concurrent-uninstall-refused.stderr.log') -Raw).Contains('INSTALL_BUSY')) 'cross-process target mutex rejects install and uninstall without target changes'

    [IO.File]::WriteAllText((Join-Path $target 'user-notes.txt'),'user file keep')
    $config=Join-Path $target 'EngineConfig.json';$config_bytes=[IO.File]::ReadAllBytes($config)
    [IO.File]::WriteAllText($config,'USER MODIFIED CONFIG')
    Run 'modified-upgrade-refused' @('install',$package,$build_tool,$target,(Join-Path $evidence_root 'modified-upgrade.json')) 2
    Check ([IO.File]::ReadAllText($config) -ceq 'USER MODIFIED CONFIG' -and [IO.File]::ReadAllText((Join-Path $target 'user-notes.txt')) -ceq 'user file keep') 'conflicting upgrade retains modified installed file and user addition'
    [IO.File]::WriteAllBytes($config,$config_bytes)
    $lock=[IO.File]::Open((Join-Path $target 'user-notes.txt'),[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    try {Run 'locked-upgrade-refused' @('install',$package,$build_tool,$target,(Join-Path $evidence_root 'locked-upgrade.json')) 2} finally {$lock.Dispose()}
    Check ((Get-FileHash $config).Hash -eq (Get-FileHash (Join-Path $package 'EngineConfig.json')).Hash) 'failed upgrade leaves existing installation bytes intact'
    $collision_source=Join-Path $evidence_root 'collision-source'
    Copy-Item -LiteralPath $package -Destination $collision_source -Recurse
    $null=New-Item -ItemType Directory -Path (Join-Path $collision_source 'Collision')
    [IO.File]::WriteAllText((Join-Path $collision_source 'Collision/child.txt'),'release extra')
    [IO.File]::WriteAllText((Join-Path $target 'Collision'),'user prefix file')
    $owner_hash=(Get-FileHash (Join-Path $target '.ailu-install-owner.json')).Hash
    Run 'staging-failure-rollback' @('install',$collision_source,$build_tool,$target,(Join-Path $evidence_root 'staging-failure.json')) 2
    Check ((Get-FileHash (Join-Path $target '.ailu-install-owner.json')).Hash -eq $owner_hash -and
        [IO.File]::ReadAllText((Join-Path $target 'Collision')) -ceq 'user prefix file' -and
        @(Get-ChildItem $evidence_root -Directory -Filter '.ailu-install-stage-*').Count -eq 0) 'failure after staging copy cleans only fresh stage and keeps original installation and user prefix file'
    Remove-Item -LiteralPath (Join-Path $target 'Collision') # Only the fixture created above.
    Run 'upgrade' @('install',$package,$build_tool,$target,(Join-Path $evidence_root 'upgrade.json'))
    $upgrade=Get-Content (Join-Path $evidence_root 'upgrade.json') -Raw | ConvertFrom-Json
    Check ([IO.File]::ReadAllText((Join-Path $target 'user-notes.txt')) -ceq 'user file keep' -and (Test-Path (Join-Path $upgrade.previous_installation 'user-notes.txt'))) 'successful upgrade preserves user file and retains rollback tree'
    [IO.File]::WriteAllText($config,'USER MODIFIED CONFIG')
    $lock=[IO.File]::Open((Join-Path $target 'Player.exe'),[IO.FileMode]::Open,[IO.FileAccess]::ReadWrite,[IO.FileShare]::None)
    try {Run 'partial-uninstall' @('uninstall',$target,(Join-Path $evidence_root 'partial-uninstall.json')) 2} finally {$lock.Dispose()}
    Check ((Test-Path (Join-Path $target '.ailu-install-owner.json')) -and
        (Get-Content (Join-Path $evidence_root 'partial-uninstall.stderr.log') -Raw).Contains('PARTIAL_UNINSTALL')) 'partial uninstall explicitly retains owner for corrected retry'
    Run 'uninstall' @('uninstall',$target,(Join-Path $evidence_root 'uninstall.json'))
    Check ((Test-Path $config) -and [IO.File]::ReadAllText($config) -ceq 'USER MODIFIED CONFIG' -and (Test-Path (Join-Path $target 'user-notes.txt')) -and -not (Test-Path (Join-Path $target 'Player.exe'))) 'uninstall retains user-modified managed file and unlisted file while removing owned unchanged executable'
    Run 'unmarked-uninstall-refused' @('uninstall',$target,(Join-Path $evidence_root 'unmarked.json')) 2
    $sentinel=Join-Path $evidence_root 'outside-sentinel.txt';[IO.File]::WriteAllText($sentinel,'outside untouched')
    $forged=Join-Path $evidence_root 'unsafe owner';$null=New-Item -ItemType Directory -Path $forged
    SaveJson @{schema=1;kind='ailu.release.install';installation_id=[Guid]::NewGuid().ToString();files=@(@{path='../outside-sentinel.txt';sha256=(Get-FileHash $sentinel).Hash})} (Join-Path $forged '.ailu-install-owner.json')
    Run 'traversal-owner-refused' @('uninstall',$forged,(Join-Path $evidence_root 'unsafe-owner.json')) 2
    Check ([IO.File]::ReadAllText($sentinel) -ceq 'outside untouched') 'unsafe owner cannot remove outside file'
    $project=Join-Path $evidence_root 'export project';$null=New-Item -ItemType Directory -Path (Join-Path $project 'Assets'),(Join-Path $project 'Config'),(Join-Path $project 'Saved')
    [IO.File]::WriteAllText((Join-Path $project 'Assets/中文 scene.txt'),'asset bytes');[IO.File]::WriteAllText((Join-Path $project 'Config/settings.json'),'{}')
    [IO.File]::WriteAllText((Join-Path $project 'Saved/private.log'),'private exclude')
    SaveJson @{_asset_directory='Assets';_config_directory='Config'} (Join-Path $project 'Export.ailuproject')
    Run 'project-export' @('project-export',(Join-Path $project 'Export.ailuproject'),(Join-Path $evidence_root 'project-export.json'))
    Run 'project-export-in-source-refused' @('project-export',(Join-Path $project 'Export.ailuproject'),(Join-Path $project 'Assets/unsafe-output.json')) 2
    Check (-not (Test-Path (Join-Path $project 'Assets/unsafe-output.json'))) 'project export refuses output in source tree'
    $export=Get-Content (Join-Path $evidence_root 'project-export.json') -Raw | ConvertFrom-Json
    Check ($export.files.Count -eq 3 -and @($export.files | Where-Object path -like 'Saved/*').Count -eq 0) 'project export inventory includes only descriptor Assets Config and excludes saved logs'
    $inputs=Join-Path $evidence_root 'crash-inputs';$null=New-Item -ItemType Directory -Path $inputs
    $log=Join-Path $inputs 'engine.log';[IO.File]::WriteAllText($log,"token: SECRET_TOKEN`n`"Authorization`": `"Bearer SECRET_AUTH`"`nC:\Users\PrivateUser\source F:\PrivateProject\asset user@example.test`n")
    $dump=Join-Path $inputs 'fixture.dmp';[IO.File]::WriteAllBytes($dump,[Text.Encoding]::UTF8.GetBytes('RAW_SECRET_DUMP'))
    $request=Join-Path $inputs 'request.json'
    $crash=@{schema=1;files=@(@{path=$log},@{path=$dump});redact_roots=@('F:\PrivateProject');environment=@{engine_version='fixture-1';build_id='build-1';password='SECRET_ENV'}}
    SaveJson $crash $request
    $crash_zip=Join-Path $evidence_root 'crash-redacted.zip';Run 'crash-redacted' @('crash-bundle',$request,$crash_zip)
    $archive=[IO.Compression.ZipFile]::OpenRead($crash_zip)
    try {
        $text='';foreach($entry in $archive.Entries){$reader=[IO.StreamReader]::new($entry.Open());$text+=$reader.ReadToEnd();$reader.Dispose()}
        Check ($text -notmatch 'SECRET_TOKEN|SECRET_AUTH|PrivateUser|PrivateProject|user@example|SECRET_ENV|RAW_SECRET_DUMP' -and $null -eq ($archive.Entries | Where-Object FullName -like 'unredacted-dumps/*')) 'default crash bundle redacts text secrets and excludes unredactable raw dump'
        $reader=[IO.StreamReader]::new($archive.GetEntry('bundle.json').Open());$bundle=$reader.ReadToEnd() | ConvertFrom-Json;$reader.Dispose()
        Check ($bundle.manual_review_required -and -not $bundle.contains_unredacted_dump -and $bundle.omitted.Count -eq 1) 'crash metadata declares manual review and omitted raw dump'
    } finally {$archive.Dispose()}
    $crash.include_unredacted_dumps=$true;SaveJson $crash $request
    $raw_zip=Join-Path $evidence_root 'explicit-raw-dump.zip';Run 'crash-explicit-raw' @('crash-bundle',$request,$raw_zip)
    $archive=[IO.Compression.ZipFile]::OpenRead($raw_zip)
    try {Check (@($archive.Entries | Where-Object FullName -like 'unredacted-dumps/*').Count -eq 1) 'raw dump included only after explicit opt-in under unredacted-dumps'} finally {$archive.Dispose()}
    foreach($path in $hashes.Keys){if((Get-FileHash $path).Hash -ne $hashes[$path]){throw 'Original package mutated'}}
    Check $true 'all original package bytes remain unchanged'
    $result='PASS'
} finally {@{schema=1;result=$result;checks=$checks;interactive='USER_SKIPPED';network='NONE'} | ConvertTo-Json -Depth 12 | Set-Content (Join-Path $evidence_root 'distribution-result.json')}
Write-Output "$result distribution: $($checks.Count) checks/executions"
