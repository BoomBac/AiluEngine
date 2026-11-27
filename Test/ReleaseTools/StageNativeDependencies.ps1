#requires -Version 7.2
param([Parameter(Mandatory)][string] $binaries, [Parameter(Mandatory)][string] $packages)
$ErrorActionPreference = 'Stop'
$worktree = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
foreach ($source in @((Join-Path $packages 'fbxsdk/lib/vs2019/x64/debug/libfbxsdk.dll'),
    (Join-Path $packages 'dxc/bin/x64/dxcompiler.dll'), (Join-Path $packages 'dxc/bin/x64/dxil.dll'),
    (Join-Path $worktree 'Engine/Ext/pix/WinPixEventRuntime.dll'))) {
    $destination = Join-Path $binaries ([IO.Path]::GetFileName($source))
    if (Test-Path -LiteralPath $destination) {
        if ((Get-FileHash -LiteralPath $source).Hash -ne (Get-FileHash -LiteralPath $destination).Hash) { throw "DLL mismatch: $destination" }
    }
    else { Copy-Item -LiteralPath $source -Destination $destination }
}