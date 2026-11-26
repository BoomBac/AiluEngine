param(
    [ValidateSet('m0', 'm1', 'm2', 'm3', 'm4', 'all')][string] $milestone = 'm0',
    [Parameter(Mandatory)][string] $output,
    [string] $suite_root = 'F:\AiluEngine\Parallel\ai-peripheral-wave2-b1fc386c',
    [string] $task = 's7',
    [string] $benchmark,
    [string] $python = 'C:\Users\BoomBac\AppData\Local\Python\pythoncore-3.14-64\python.exe'
)
$repo_root = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..'))
$wrapper = Join-Path $repo_root 'Scripts\Parallel\PeripheralWorkspace.ps1'
& $wrapper -action Check -suite_root $suite_root -task $task
$test_names = @{ m0 = 'test_adapters.py'; m1 = 'test_analysis.py'; m2 = 'test_capture.py'; m3 = 'test_history.py'; m4 = 'test_delivery.py'; all = 'run_all.py' }
$arguments = @('-X', 'utf8', '-B', (Join-Path $repo_root ('Test\DiagnosticsDashboard\' + $test_names[$milestone])), '--output', $output,
    '--profile', 'F:/AiluEngine/TestArtifacts/surfel_reliability/m3/resume_20261110_01/geometry_cpu/analysis/profile.json',
    '--capture', 'F:/AiluEngine/TestArtifacts/RenderArchitecture_M4_20261124/baseline-valid/captures/ToneMapping/session_3/capture.json')
if ($milestone -in @('m2', 'all')) {
    $arguments += @('--native-executable', (Join-Path $suite_root "artifacts\$task\s7-native\debug\DiagnosticsDashboardNativeFixture.exe"))
}
if ($benchmark) { $arguments += @('--benchmark', $benchmark) }
& $wrapper -action Invoke -suite_root $suite_root -task $task -resource Cpu -command_path $python -command_args $arguments
