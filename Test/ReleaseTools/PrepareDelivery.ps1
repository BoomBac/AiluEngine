#requires -Version 7.2
param([Parameter(Mandatory)][string] $binary_root,[Parameter(Mandatory)][string] $evidence_root)
$ErrorActionPreference='Stop'
if(Test-Path $evidence_root){throw 'Choose fresh delivery root'}
if(-not [IO.Path]::GetFullPath($evidence_root).StartsWith('F:\AiluEngine\TestArtifacts\',[StringComparison]::OrdinalIgnoreCase)){throw 'Delivery belongs under F: task artifacts'}
$null=New-Item -ItemType Directory -Path $evidence_root
$packages=[Collections.Generic.List[object]]::new()
foreach($product in @(@{folder='release-tool';name='ReleaseTools';framework='net8.0'},@{folder='ui';name='AiluBuildUI';framework='net8.0-windows'})){
    $stage=Join-Path $evidence_root $product.name;$null=New-Item -ItemType Directory -Path $stage
    $files=[Collections.Generic.List[object]]::new()
    foreach($suffix in @('.exe','.dll','.deps.json','.runtimeconfig.json')){
        $source=Join-Path (Join-Path $binary_root $product.folder) ($product.name+$suffix)
        $destination=Join-Path $stage ($product.name+$suffix)
        Copy-Item -LiteralPath $source -Destination $destination
        $hash=(Get-FileHash $source).Hash
        if((Get-FileHash $destination).Hash -ne $hash){throw 'Delivery copy mismatch'}
        $files.Add(@{name=[IO.Path]::GetFileName($source);sha256=$hash;bytes=(Get-Item $source).Length})
    }
    [IO.File]::WriteAllText((Join-Path $stage 'README.txt'),($product.name+' Debug '+$product.framework+"`n"+
        'Requires the matching .NET 8 runtime (Windows Desktop runtime for AiluBuildUI). No runtime/global install is performed. '+
        'ReleaseTools verify/install/archive require an explicitly supplied existing AiluBuild.exe and its runtime dependencies. '+
        'Use ReleaseTools --help and the S6 maintainer guide. Crash bundles stay offline and require manual review before sharing.'))
    $zip=Join-Path $evidence_root ($product.name+'-Debug-'+$product.framework+'.zip')
    [IO.Compression.ZipFile]::CreateFromDirectory($stage,$zip)
    $packages.Add(@{name=$product.name;framework=$product.framework;path=$zip;sha256=(Get-FileHash $zip).Hash;bytes=(Get-Item $zip).Length;files=$files})
}
& dotnet (Join-Path $evidence_root 'ReleaseTools/ReleaseTools.dll') --help | Set-Content (Join-Path $evidence_root 'tool-help.log')
if($LASTEXITCODE -ne 0){throw 'Staged CLI help failed'}
@{schema=1;result='PASS';packages=$packages;excluded='PDB and runtimeconfig.dev.json developer paths';cli_help_exit=0;ui_launch='USER_SKIPPED'} |
    ConvertTo-Json -Depth 8 | Set-Content (Join-Path $evidence_root 'delivery-manifest.json')
Write-Output 'PASS: two managed delivery zips; staged CLI help 0; no native UI launch'
