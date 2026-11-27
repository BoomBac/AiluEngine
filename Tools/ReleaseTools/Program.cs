using System.Text.Json;
using Ailu.ReleaseTools;

try
{
    if (args.Length == 0 || args[0] is "--help" or "-h")
    {
        Console.WriteLine("ReleaseTools summary <report> <output.json> [package] | " +
            "install <package> <AiluBuild.exe> <target> <receipt.json> | uninstall <target> <receipt.json> | " +
            "archive <package> <AiluBuild.exe> <portable.zip> | project-export <project.ailuproject> <output.json> | " +
            "crash-bundle <explicit-request.json> <output.zip> | prepare-run <package> <run-root> <fresh-output.json> | " +
            "verify <package> <AiluBuild.exe> <fresh-output.json> | compare <before-summary> <after-summary> <output.json> | " +
            "history <report> <history-directory> [package]");
        return 0;
    }
    if (args[0] is "install" or "uninstall" or "archive" or "project-export" or "crash-bundle")
    {
        var output_path = Path.GetFullPath(args[^1]);
        System.Text.Json.Nodes.JsonObject distribution;
        switch (args[0])
        {
            case "install" when args.Length == 5: distribution = Distribution.Install(args[1], args[2], args[3], output_path); break;
            case "uninstall" when args.Length == 3: distribution = Distribution.Uninstall(args[1], output_path); break;
            case "archive" when args.Length == 4:
                distribution = Distribution.Archive(args[1], args[2], output_path); Console.WriteLine(distribution.ToJsonString()); return 0;
            case "project-export" when args.Length == 3:
                if (Path.Exists(output_path) || Path.Exists(output_path + ".html")) throw new IOException("Choose fresh output");
                distribution = Distribution.ProjectExport(args[1], output_path); break;
            case "crash-bundle" when args.Length == 3:
                distribution = Distribution.CrashBundle(args[1], output_path); Console.WriteLine(distribution.ToJsonString()); return 0;
            default: throw new ArgumentException("Invalid distribution command arguments; see --help");
        }
        try { BuildReports.WritePair(output_path, distribution); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or JsonException or InvalidOperationException or
            NotSupportedException)
        { throw new IOException($"PARTIAL_OPERATION: {args[0]} completed; receipt failed at {output_path}: {error.Message}", error); }
        Console.WriteLine(output_path); return 0;
    }
    if (args[0] == "prepare-run" && args.Length == 4)
    {
        if (Path.Exists(args[3])) throw new IOException("Choose fresh output");
        PackageChecks.Inspect(args[1]);
        var run = RunCopies.Prepare(args[1], args[2]);
        BuildReports.WriteNew(args[3], new System.Text.Json.Nodes.JsonObject { ["schema"] = 1, ["run"] = run,
            ["executable"] = Path.Combine(run, "Player.exe"), ["user_data"] = Path.Combine(run, "UserData") }.ToJsonString());
        return 0;
    }
    if (args[0] == "verify" && args.Length == 4) return PackageChecks.Verify(args[1], args[2], args[3]);
    System.Text.Json.Nodes.JsonObject result;
    string output;
    switch (args[0])
    {
        case "summary" when args.Length is 3 or 4:
            result = BuildReports.Summarize(args[1], args.Length == 4 ? args[3] : null);
            output = args[2];
            break;
        case "compare" when args.Length == 4:
            result = BuildReports.Compare(BuildReports.ReadObject(args[1]), BuildReports.ReadObject(args[2]));
            output = args[3];
            break;
        case "history" when args.Length is 3 or 4:
            result = BuildReports.Summarize(args[1], args.Length == 4 ? args[3] : null);
            output = BuildReports.Record(result, args[2]);
            Console.WriteLine(output);
            return 0;
        default: throw new ArgumentException("Invalid command or argument count; see --help");
    }
    BuildReports.WritePair(output, result);
    Console.WriteLine(Path.GetFullPath(output));
    return 0;
}
catch (Exception error) when (error is IOException or InvalidDataException or JsonException or InvalidOperationException or
    ArgumentException or UnauthorizedAccessException or FormatException or OverflowException or BadImageFormatException)
{
    Console.Error.WriteLine(error.Message);
    return 2;
}
