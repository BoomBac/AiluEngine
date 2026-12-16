param([Parameter(Mandatory)][string]$OutputDirectory, [string]$Python = 'python')
$ErrorActionPreference = 'Stop'
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
$raw = "$OutputDirectory/raw.etl"
& dotnet "$OutputDirectory/dotnet-artifacts/bin/BinlogExport/release/BinlogExport.dll" "$OutputDirectory/build.binlog" "$OutputDirectory/binlog.jsonl"
if ($LASTEXITCODE -ne 0) { throw 'Binlog replay failed.' }
foreach ($sample in @('TopHeaders', 'RecursiveTemplateInspector', 'BottleneckCompileFinder', 'LongCodeGenFinder', 'FunctionBottlenecks')) {
    $executable = "$OutputDirectory/cpp-build-insights-samples/out/x64/Release/$sample/$sample.exe"
    & $executable $raw 30 *> "$OutputDirectory/official-$sample.txt"
    if ($LASTEXITCODE -ne 0) { throw "Analysis failed: $sample" }
}
& "$OutputDirectory/analyzers/ExportInsights.exe" $raw "$OutputDirectory/insights" *> "$OutputDirectory/export-insights.log"
if ($LASTEXITCODE -ne 0) { throw 'SDK export failed.' }
& $Python "$PSScriptRoot/Analyze-Compile.py" $OutputDirectory *> "$OutputDirectory/analysis.log"
if ($LASTEXITCODE -ne 0) { throw 'Analysis failed; see analysis.log.' }
& $Python "$PSScriptRoot/Inventory-Dependencies.py" $OutputDirectory *> "$OutputDirectory/inventory.log"
if ($LASTEXITCODE -ne 0) { throw 'Dependency inventory failed; see inventory.log.' }
& $Python "$PSScriptRoot/Write-CompileSummary.py" $OutputDirectory
if ($LASTEXITCODE -ne 0) { throw 'Summary generation failed.' }
& $Python "$PSScriptRoot/Verify-Compile.py" $OutputDirectory *> "$OutputDirectory/verification.log"
if ($LASTEXITCODE -ne 0) { throw 'Data verification failed; see verification.log.' }
& $Python "$PSScriptRoot/Write-CompileArchitecture.py" $OutputDirectory *> "$OutputDirectory/architecture-evidence.log"
if ($LASTEXITCODE -ne 0) { throw 'Architecture evidence generation failed; see architecture-evidence.log.' }
& $Python "$PSScriptRoot/Locate-TemplateSources.py" $OutputDirectory *> "$OutputDirectory/template-source-locations.log"
if ($LASTEXITCODE -ne 0) { throw 'Template source navigation failed; see template-source-locations.log.' }
