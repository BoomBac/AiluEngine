using System.Text.Json;
using Ailu.ReleaseTools;

try
{
    if (args.Length == 0 || args[0] is "--help" or "-h")
    {
        Console.WriteLine("ReleaseTools summary <report> <output.json> [package] | " +
            "compare <before-summary> <after-summary> <output.json> | history <report> <history-directory> [package]");
        return 0;
    }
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