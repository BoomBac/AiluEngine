#requires -Version 7.2
param([Parameter(Mandatory)][string] $tool_dll, [Parameter(Mandatory)][string] $build_tool,
    [Parameter(Mandatory)][string] $package, [Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference='Stop'
if(Test-Path -LiteralPath $evidence_root){throw 'Choose fresh evidence directory'}
$null=New-Item -ItemType Directory -Path $evidence_root
$checks=[Collections.Generic.List[object]]::new()
function Verify([string] $label,[string] $input_package,[int] $expected) {
    $output=Join-Path $evidence_root ($label+'.json')
    $start=[Diagnostics.ProcessStartInfo]::new('dotnet');$start.UseShellExecute=$false;$start.WorkingDirectory=$evidence_root
    $start.RedirectStandardOutput=$true;$start.RedirectStandardError=$true
    foreach($arg in @($tool_dll,'verify',$input_package,$build_tool,$output)){$start.ArgumentList.Add($arg)}
    $p=[Diagnostics.Process]::Start($start);$stdout=$p.StandardOutput.ReadToEndAsync();$stderr=$p.StandardError.ReadToEndAsync()
    $p.WaitForExit();$code=$p.ExitCode
    [IO.File]::WriteAllText($output+'.cli.stdout.log',$stdout.GetAwaiter().GetResult())
    [IO.File]::WriteAllText($output+'.cli.stderr.log',$stderr.GetAwaiter().GetResult())
    $p.Dispose();$checks.Add(@{name=$label;exit_code=$code;expected=$expected;passed=($code -eq $expected)})
    if($code -ne $expected){throw "$label expected $expected got $code; inspect $output.cli.stderr.log"}
}
$result='FAIL'
try {
    Verify 'original' $package 0
    Verify 'trailing-separator' ($package.TrimEnd('\','/')+[IO.Path]::DirectorySeparatorChar) 0
    $a=(Get-Content (Join-Path $evidence_root 'original.json') -Raw | ConvertFrom-Json).binaries | ConvertTo-Json -Depth 8 -Compress
    $b=(Get-Content (Join-Path $evidence_root 'trailing-separator.json') -Raw | ConvertFrom-Json).binaries | ConvertTo-Json -Depth 8 -Compress
    if($a -cne $b -or $a -eq '[]'){throw 'Root PE dependency checks differ with trailing separator'}
    $moved=Join-Path $evidence_root '移动包 with spaces'
    Copy-Item -LiteralPath $package -Destination $moved -Recurse
    Verify 'moved' $moved 0
    $manifest_path=Join-Path $moved 'Data/manifest.json'
    $manifest_bytes=[IO.File]::ReadAllBytes($manifest_path)
    $manifest=Get-Content $manifest_path -Raw | ConvertFrom-Json
    $payload=Join-Path $moved ('Data/'+$manifest.assets[0].files[0].path)
    $bytes=[IO.File]::ReadAllBytes($payload);$bad=[byte[]]$bytes.Clone();$bad[0]=$bad[0] -bxor 1
    [IO.File]::WriteAllBytes($payload,$bad);Verify 'bad-hash' $moved 4
    [IO.File]::WriteAllBytes($payload,$bytes)
    Move-Item -LiteralPath $payload -Destination ($payload+'.fixture-backup');Verify 'missing-payload' $moved 2
    Move-Item -LiteralPath ($payload+'.fixture-backup') -Destination $payload
    $support=Join-Path $moved ('Data/'+$manifest.runtimeSupportFiles[0].path)
    Move-Item -LiteralPath $support -Destination ($support+'.fixture-backup');Verify 'missing-support' $moved 2
    Move-Item -LiteralPath ($support+'.fixture-backup') -Destination $support
    $manifest.assets[0].files[0].path='../outside.bin'
    $manifest | ConvertTo-Json -Depth 40 | Set-Content $manifest_path
    Verify 'traversal' $moved 2
    [IO.File]::WriteAllBytes($manifest_path,$manifest_bytes)
    [IO.File]::WriteAllText((Join-Path $moved 'forbidden.cpp'),'fixture source')
    Verify 'source-exclusion' $moved 2
    Remove-Item -LiteralPath (Join-Path $moved 'forbidden.cpp')
    Move-Item -LiteralPath (Join-Path $moved 'dxcompiler.dll') -Destination (Join-Path $moved 'dxcompiler.dll.fixture-backup')
    Verify 'missing-runtime-dependency' $moved 2
    Move-Item -LiteralPath (Join-Path $moved 'dxcompiler.dll.fixture-backup') -Destination (Join-Path $moved 'dxcompiler.dll')
    foreach($suffix in @('stdout','stderr')) {
        $label='preexisting-'+$suffix
        $guard=Join-Path $evidence_root ($label+'.json.'+$suffix+'.log')
        [IO.File]::WriteAllText($guard,'owned conflict fixture')
        Verify $label $moved 2
        if([IO.File]::ReadAllText($guard) -cne 'owned conflict fixture' -or
            (Test-Path (Join-Path $evidence_root ($label+'.json.producer.json')))){throw 'Existing log preflight had side effects'}
    }
    $bad_pe=Join-Path $moved 'malformed-fixture.dll'
    [IO.File]::WriteAllText($bad_pe,'not a PE image')
    Verify 'malformed-pe' $moved 2
    Remove-Item -LiteralPath $bad_pe
    Verify 'corrected-retry' $moved 0
    $result='PASS'
}
finally {
    @{schema=1;result=$result;checks=$checks;runtime='NOT_RUN';visual='USER_SKIPPED'} | ConvertTo-Json -Depth 7 |
        Set-Content (Join-Path $evidence_root 'validation-result.json')
}
Write-Output "$result release verifier: $($checks.Count) real CLI executions"
