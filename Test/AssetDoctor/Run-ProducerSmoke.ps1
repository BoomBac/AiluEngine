param([Parameter(Mandatory)][string] $evidence_root,
      [ValidateSet('BuildAssetGraphSmoke','EditorTaskServiceSmoke','EditorProgressSmoke')][string] $target = 'BuildAssetGraphSmoke')
$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $evidence_root)) { New-Item -ItemType Directory -Path $evidence_root | Out-Null }
$worktree = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$suite = (Resolve-Path (Join-Path $worktree '../..')).Path
$task = [IO.Path]::GetFileName($worktree)
$manifest = Get-Content -Raw -LiteralPath (Join-Path $suite "tasks/$task.json") | ConvertFrom-Json
if ($manifest.worktree -ne $worktree) { throw 'Worktree/manifest mismatch' }
# Only this task's freshly built Engine and input-only SDK snapshot, plus system DLLs.
$env:PATH = @("$suite\artifacts\$task\out\test\bin\x64\debug", "$suite\deps\Packages\dxc\bin\x64",
              "$suite\deps\Packages\fbxsdk\lib\vs2019\x64\debug", "$worktree\Engine\Ext\pix", "$env:SystemRoot\System32", "$env:SystemRoot\System32\WindowsPowerShell\v1.0") -join ';'
$info = [Diagnostics.ProcessStartInfo]::new("$suite\artifacts\$task\out\test\bin\x64\debug\$target.exe")
$info.UseShellExecute = $false
$info.CreateNoWindow = $true
$info.RedirectStandardOutput = $true
$info.RedirectStandardError = $true
$info.WorkingDirectory = $evidence_root
$info.ArgumentList.Add($evidence_root)
$process = [Diagnostics.Process]::Start($info)
$stdout, $stderr = $process.StandardOutput.ReadToEndAsync(), $process.StandardError.ReadToEndAsync()
$process.WaitForExit()
$stdout.GetAwaiter().GetResult() | Set-Content (Join-Path $evidence_root 'smoke.stdout.log') -Encoding utf8
$stderr.GetAwaiter().GetResult() | Set-Content (Join-Path $evidence_root 'smoke.stderr.log') -Encoding utf8
$code = $process.ExitCode
@{ exit_code = $code; path = $env:PATH; executable = $info.FileName; utc = [DateTime]::UtcNow.ToString('o') } |
    ConvertTo-Json | Set-Content (Join-Path $evidence_root 'smoke.result.json') -Encoding utf8
$process.Dispose()
if ($code -ne 0) { throw "Producer smoke failed: $code" }
Write-Output "Producer smoke PASS: $evidence_root"
