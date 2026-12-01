using System.Text.Json;
using Ailu.DiagSessionProfiler;

var artifact_root = args.Length > 0
    ? Path.GetFullPath(args[0])
    : throw new ArgumentException("Pass an output directory under F:/AiluEngine/TestArtifacts.");
Directory.CreateDirectory(artifact_root);

foreach (var interval_ms in new[] { 1.0, 10.0, 0.25 })
{
    var output_dir = Path.Combine(artifact_root, interval_ms.ToString("0.###", System.Globalization.CultureInfo.InvariantCulture));
    Directory.CreateDirectory(output_dir);
    var model = new TraceModel
    {
        TargetProcessName = "SamplingUnitTest.exe",
        TargetPid = 42,
        TotalSamples = 3,
        TargetSamples = 2,
        DurationSeconds = 0.02,
    };
    model.Machine.SampleIntervalMs = interval_ms;
    model.ProcessNames[42] = model.TargetProcessName;
    model.ProcessSamples[42] = 2;
    model.Modules[(42, 0x1000)] = new ModuleRecord { Pid = 42, Name = "SamplingUnitTest.exe", Base = 0x1000, Size = 0x1000 };
    model.Threads[7] = new ThreadRecord { Tid = 7, Pid = 42, Samples = 2, StartFunction = "SamplingUnitTest.exe" };
    model.Samples.Add(new SampleRecord { Pid = 42, Tid = 7, Address = 0x1010, Time = 0.001, Module = "SamplingUnitTest.exe" });
    model.Samples.Add(new SampleRecord { Pid = 42, Tid = 7, Address = 0x1020, Time = 0.011, Module = "SamplingUnitTest.exe" });
    model.Stacks.Add(new StackRecord { Pid = 42, Tid = 7, Leaf = 0x1010, Frames = [0x1010] });
    model.Stacks.Add(new StackRecord { Pid = 42, Tid = 7, Leaf = 0x1020, Frames = [0x1020] });

    var package = new PackageInfo { SourceFile = "sampling.diagsession", SourceBytes = 1 };
    var symbols = new SymbolTable();
    symbols.Add("SamplingUnitTest.exe", 0x10, new SymbolTable.Entry { Function = "FirstSample", Source = "pdb" });
    symbols.Add("SamplingUnitTest.exe", 0x20, new SymbolTable.Entry { Function = "SecondSample", Source = "pdb" });
    using var log = new Logger(null);
    var options = new Options { Input = "sampling.diagsession", Output = output_dir, Top = 10 };
    ReportBuilder.Build(options, package, model, symbols, log);

    var report = File.ReadAllText(Path.Combine(output_dir, "report.md"));
    var expected_interval = interval_ms.ToString("0.###", System.Globalization.CultureInfo.InvariantCulture);
    if (!report.Contains($"间隔 {expected_interval} ms（1 个采样 ≈ {expected_interval} ms 单核 CPU 时间）", StringComparison.Ordinal) ||
        !report.Contains($"采样单位：1 个采样 ≈ {expected_interval} ms 的单核 CPU 时间", StringComparison.Ordinal) ||
        (interval_ms != 1.0 && report.Contains("1 个采样 ≈ 1 ms", StringComparison.Ordinal)))
    {
        throw new InvalidOperationException($"ReportBuilder emitted an incorrect sampling interval for {expected_interval} ms.");
    }

    using var json = JsonDocument.Parse(File.ReadAllText(Path.Combine(output_dir, "profile.json")));
    var capture = json.RootElement.GetProperty("capture");
    if (capture.GetProperty("sample_interval_ms").GetDouble() != interval_ms ||
        capture.GetProperty("target_samples").GetInt64() != 2)
    {
        throw new InvalidOperationException($"Structured sample interval/count changed for {expected_interval} ms.");
    }
}

Console.WriteLine("DiagSessionProfilerSamplingTests: 3 intervals passed; report text and JSON retain actual interval and sample counts.");
