using System.Text.Json;
using Ailu.ReleaseTools;

try
{
    if (args.Length == 0 || args[0] is "--help" or "-h")
    {
        Console.WriteLine("ReleaseTools summary <report> <output.json> [package] | " +
            "prepare-run <package> <run-root> <fresh-output.json> | verify <package> <AiluBuild.exe> <fresh-output.json> | compare <before-summary> <after-summary> <output.json> | history <report> <history-directory> [package]");
        return 0;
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
    ArgumentException or UnauthorizedAccessException or FormatException or OverflowException)
{
    Console.Error.WriteLine(error.Message);
    return 2;
}