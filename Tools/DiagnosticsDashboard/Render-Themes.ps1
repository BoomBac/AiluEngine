param(
    [Parameter(Mandatory)][string] $report_directory,
    [Parameter(Mandatory)][string] $output,
    [string] $browser = 'C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe'
)
$ErrorActionPreference = 'Stop'
$report_directory = [IO.Path]::GetFullPath($report_directory)
$output = [IO.Path]::GetFullPath($output)
if (Test-Path -LiteralPath $output) { throw 'Use a fresh output directory' }
if (-not (Test-Path -LiteralPath $browser)) { throw 'Headless Edge unavailable' }
New-Item -ItemType Directory -Path $output | Out-Null
$results = @()
foreach ($theme in @('light', 'dark')) {
    $html = Join-Path $report_directory "report.$theme.html"
    if (-not (Test-Path -LiteralPath $html)) { throw "Missing report: $html" }
    $png = Join-Path $output "$theme.png"
    $profile = Join-Path $output "profile-$theme"
    $arguments = @('--headless=new', '--disable-gpu', '--no-first-run', '--no-default-browser-check', '--disable-background-networking',
        '--disable-sync', '--disable-extensions', '--metrics-recording-only', '--window-size=1440,1000', '--virtual-time-budget=1000',
        "--user-data-dir=$profile", "--screenshot=$png", ([Uri]::new($html).AbsoluteUri))
    $process = Start-Process -FilePath $browser -ArgumentList $arguments -WindowStyle Hidden -PassThru `
        -RedirectStandardOutput (Join-Path $output "$theme.stdout.log") -RedirectStandardError (Join-Path $output "$theme.stderr.log")
    $completed = $false
    try {
        $completed = $process.WaitForExit(30000)
        if (-not $completed) { throw 'Task-owned headless browser timed out' }
        $process.WaitForExit()
        if ($process.ExitCode -ne 0 -or -not (Test-Path -LiteralPath $png)) { throw 'Headless screenshot failed' }
        $bytes = [IO.File]::ReadAllBytes($png)
        if ($bytes.Length -lt 24 -or [Convert]::ToHexString($bytes[0..7]) -ne '89504E470D0A1A0A') { throw 'PNG signature invalid' }
        $results += @{theme=$theme; pid=$process.Id; exit_code=$process.ExitCode; html=$html; html_sha256=(Get-FileHash $html).Hash;
            screenshot=$png; screenshot_sha256=(Get-FileHash $png).Hash; browser_arguments=$arguments; gpu_disabled=$true}
    } finally {
        if (-not $completed -and -not $process.HasExited) { Stop-Process -Id $process.Id; $process.WaitForExit() }
    }
}
@{status='PASS'; level='Headless HTML render transport; visual inspection recorded separately'; browser=$browser;
    browser_version=(Get-Item -LiteralPath $browser).VersionInfo.FileVersion; viewport='1440x1000'; results=$results} |
    ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $output 'render-validation.json') -Encoding utf8
