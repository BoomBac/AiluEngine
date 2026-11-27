using Ailu.ReleaseTools;
using System.Text.Json;
using System.Text.Json.Nodes;

if (args.Length != 3) { Console.Error.WriteLine("<fresh-evidence-root> <real-report> <real-package>"); return 2; }
var root = Path.GetFullPath(args[0]);
if (!root.StartsWith(@"F:\AiluEngine\TestArtifacts\", StringComparison.OrdinalIgnoreCase) || Directory.Exists(root)) return 2;
Directory.CreateDirectory(root);
var checks = new List<object>();
void Require(bool condition, string message)
{
    checks.Add(new { name = message, passed = condition });
    if (!condition) throw new Exception(message);
}
void Refuses(Action action, string message)
{
    var refused = false;
    try { action(); }
    catch (Exception error) when (error is IOException or InvalidDataException or JsonException or InvalidOperationException or FormatException)
    { refused = true; }
    Require(refused, message);
}
void Write(string path, string value) { Directory.CreateDirectory(Path.GetDirectoryName(path)!); File.WriteAllText(path, value); }
var result = "FAIL";
try
{
    // Known literal bytes form an independent oracle: 3 + 5 payload bytes + 2 binary bytes + manifest's actual UTF8 size.
    var package = Path.Combine(root, "package 空格");
    Write(Path.Combine(package, "Data", "a.bin"), "abc");
    Write(Path.Combine(package, "Data", "b.bin"), "12345");
    Write(Path.Combine(package, "Player.exe"), "xx"); // Never executed.
    var manifest_path = Path.Combine(package, "Data", "manifest.json");
    var manifest = """
        {"version":1,"buildId":"alpha","assets":[
        {"guid":"a","type":"Texture","logicalPath":"project://A","payload":"a.bin","size":3,"files":[{"path":"a.bin","size":3}]},
        {"guid":"b","type":"Texture","payload":"b.bin","size":5}]}
        """;
    Write(manifest_path, manifest);
    var report_path = Path.Combine(root, "one", "build-report.json");
    var report = new JsonObject { ["schema"] = 1, ["command"] = "build", ["buildId"] = "alpha",
        ["project"] = "Example", ["profile"] = "dev", ["package"] = package,
        ["success"] = true, ["exitCode"] = 0, ["assetCount"] = 2, ["cookedCount"] = 2, ["cacheHitCount"] = 0,
        ["stages"] = new JsonArray(new JsonObject { ["name"] = "Cook", ["success"] = true, ["completed"] = 2, ["total"] = 2 }) };
    Write(report_path, report.ToJsonString());
    var first = BuildReports.Summarize(report_path);
    Require(first["physical_package_bytes"]!.GetValue<long>() == 10 + new FileInfo(manifest_path).Length,
        "physical bytes include binary and manifest exactly once");
    Require(first["physical_file_count"]!.GetValue<int>() == 4, "physical file count independent oracle");
    Require(first["logical_asset_file_bytes"]!.GetValue<long>() == 8, "logical asset attribution excludes binary and manifest");
    Require(first["types"]![0]!["asset_count"]!.GetValue<long>() == 2 && first["types"]![0]!["file_bytes"]!.GetValue<long>() == 8,
        "type totals match two fixtures");
    Require(first["duration_ms"] is null && first["stages"]![0]!["duration_ms"] is null, "missing duration stays null");
    var history = Path.Combine(root, "history");
    var first_history = BuildReports.Record(first, history);
    Require(first_history == BuildReports.Record(first, history) && Directory.GetFiles(history).Length == 1, "identical history import is idempotent");
    Write(Path.Combine(package, "Data", "b.bin"), "1234567");
    report["buildId"] = "bravo"; report["cacheHitCount"] = 2; report["cookedCount"] = 0;
    var second_path = Path.Combine(root, "two", "build-report.json");
    Write(second_path, report.ToJsonString());
    Write(manifest_path, manifest.Replace("alpha", "bravo"));
    Refuses(() => BuildReports.Summarize(report_path), "historical build report refuses same-named package replaced by a later build");
    var second = BuildReports.Summarize(second_path);
    var second_history = BuildReports.Record(second, history);
    Require(first_history != second_history && Directory.GetFiles(history).Length == 2, "same filename different build ids retain both histories");
    var comparison = BuildReports.Compare(first, second);
    Require(comparison["physical_package_bytes_delta"]!.GetValue<long>() == 2, "physical delta reflects actual file growth");
    Require(comparison["cache_hit_count_delta"]!.GetValue<long>() == 2 && comparison["duration_ms_delta"] is null, "cache comparison preserves absent time");
    Require(comparison["assets"]!.AsArray().Count == 1 && comparison["assets"]![0]!["guid"]!.GetValue<string>() == "b", "comparison identifies changed asset");
    Require(comparison["types"]![0]!["file_bytes_delta"]!.GetValue<long>() == 2, "type delta matches independent byte growth");
    BuildReports.WriteNew(Path.Combine(root, "comparison.json"), comparison.ToJsonString());
    BuildReports.WriteNew(Path.Combine(root, "comparison.html"), BuildReports.Html(comparison));
    var verify = report.DeepClone().AsObject();
    verify["command"] = "verify"; verify["buildId"] = "verification-run-id";
    var verify_path = Path.Combine(root, "verify.json");
    Write(verify_path, verify.ToJsonString());
    Require(BuildReports.Summarize(verify_path)["package_attribution"]!.GetValue<string>() == "measured-package-only",
        "verify run id is independent of package build id");
    var failed_pair = Path.Combine(root, new string('x', 250) + ".json");
    BuildReports.WriteNew(failed_pair, "probe");
    Require(File.Exists(failed_pair), "JSON destination is valid before second-output filename failure");
    File.Delete(failed_pair); // Only the file created by this fixture.
    Refuses(() => BuildReports.WritePair(failed_pair, comparison), "second output filename failure is explicit");
    Require(!File.Exists(failed_pair) && Directory.GetFiles(root, ".ailu-*.tmp").Length == 0,
        "second output failure rolls back owned JSON and temporary files");
    BuildReports.WritePair(Path.Combine(root, "retry.json"), comparison);
    Require(File.Exists(Path.Combine(root, "retry.json.html")), "pair can be retried with corrected output");
    var sparse_path = Path.Combine(root, "sparse.json");
    Write(sparse_path, """{"schema":1,"buildId":"sparse"}""");
    var sparse = BuildReports.Summarize(sparse_path);
    Require(sparse["asset_count"] is null && sparse["cache_hit_count"] is null && sparse["stages"] is null, "missing optional values are unavailable");
    Require(BuildReports.Compare(sparse, second)["assets"] is null, "missing asset list is not an empty list");
    Write(Path.Combine(root, "broken.json"), "{broken");
    Refuses(() => BuildReports.Summarize(Path.Combine(root, "broken.json")), "corrupt JSON fails explicitly");
    Write(sparse_path, """{"schema":2}""");
    Refuses(() => BuildReports.Summarize(sparse_path), "unknown report schema refused");
    Write(sparse_path, """{"schema":1,"assetCount":18446744073709551615}""");
    Refuses(() => BuildReports.Summarize(sparse_path), "numeric overflow fails explicitly");
    Write(sparse_path, """{"schema":1,"stages":[null]}""");
    Refuses(() => BuildReports.Summarize(sparse_path), "invalid stage refused instead of dropped");
    Write(manifest_path, manifest.Replace("a.bin", "../a.bin"));
    Refuses(() => BuildReports.Summarize(report_path), "manifest traversal refused");
    Write(manifest_path, manifest.Replace("a.bin", "missing.bin"));
    Refuses(() => BuildReports.Summarize(report_path), "missing payload fails explicitly");
    var html = BuildReports.Html(new JsonObject { ["diagnostic"] = "<script>bad</script>" });
    var encoded = html[(html.IndexOf("<pre>", StringComparison.Ordinal) + 5)..html.IndexOf("</pre>", StringComparison.Ordinal)];
    Require(!html.Contains("<script>bad</script>") && JsonNode.Parse(System.Net.WebUtility.HtmlDecode(encoded))!["diagnostic"]!.GetValue<string>() ==
        "<script>bad</script>", "HTML encodes input without script injection and round-trips diagnostic");
    Refuses(() => BuildReports.WriteNew(first_history, "replacement"), "existing history cannot be overwritten");
    var canceled = new CancellationToken(true);
    var cancellation_observed = false;
    try { BuildReports.Summarize(report_path, cancellation: canceled); } catch (OperationCanceledException) { cancellation_observed = true; }
    Require(cancellation_observed, "cancel before scan performs no work");
    var real = BuildReports.Summarize(args[1], args[2]);
    var real_files = Directory.GetFiles(args[2], "*", SearchOption.AllDirectories);
    Require(real["physical_file_count"]!.GetValue<int>() == real_files.Length && real["physical_package_bytes"]!.GetValue<long>() ==
        real_files.Sum(path => new FileInfo(path).Length), "real PackageBuilderSmoke package matches independent directory scan");
    BuildReports.WriteNew(Path.Combine(root, "real-summary.json"), real.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
    BuildReports.WriteNew(Path.Combine(root, "real-summary.html"), BuildReports.Html(real));
    var package_hashes = real_files.ToDictionary(path => path, path => Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(path))));
    var run_copy = RunCopies.Prepare(args[2], Path.Combine(root, "runs"));
    Require(BuildReports.ReadObject(Path.Combine(run_copy, "player.json"))["userDataRoot"]!.GetValue<string>() == Path.Combine(run_copy, "UserData"),
        "run copy uses private user data root");
    Require(package_hashes.All(pair => Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(pair.Key))) == pair.Value),
        "run copy leaves all published package bytes unchanged");
    Require(File.Exists(Path.Combine(run_copy, "Player.exe")) && File.Exists(Path.Combine(run_copy, "Data", "manifest.json")), "run copy contains executable and manifest");
    var another_copy = RunCopies.Prepare(args[2], Path.Combine(root, "runs"));
    Require(run_copy != another_copy, "each Player run copy has independent state");
    Refuses(() => RunCopies.Prepare(args[2], Path.Combine(args[2], "inside")), "run copy inside source package refused");
    var run_canceled = false;
    try { RunCopies.Prepare(args[2], Path.Combine(root, "canceled-runs"), new CancellationToken(true)); }
    catch (OperationCanceledException) { run_canceled = true; }
    Require(run_canceled && !Directory.Exists(Path.Combine(root, "canceled-runs")), "pre-canceled run copy creates no state");
    var bad_run_source = Path.Combine(root, "bad-run-source");
    Write(Path.Combine(bad_run_source, "player.json"), "{\"version\":1}");
    Write(Path.Combine(bad_run_source, "player.json.run.tmp"), "fixture collision");
    var failed_run_root = Path.Combine(root, "failed-runs");
    Refuses(() => RunCopies.Prepare(bad_run_source, failed_run_root), "private launch-config write failure is explicit");
    Require(Directory.GetDirectories(failed_run_root).Length == 0 && File.Exists(Path.Combine(bad_run_source, "player.json.run.tmp")),
        "failed copy removes only its owned GUID directory and retains source");
    File.Delete(Path.Combine(bad_run_source, "player.json.run.tmp")); // Only this fixture's file.
    Require(Directory.Exists(RunCopies.Prepare(bad_run_source, failed_run_root)), "failed copy can retry after correcting source");
    result = "PASS";
}
catch (Exception error) { Console.Error.WriteLine(error); }
finally
{
    File.WriteAllText(Path.Combine(root, "test-result.json"),
        JsonSerializer.Serialize(new { schema = 1, result, checks }, new JsonSerializerOptions { WriteIndented = true }));
}
Console.WriteLine($"{result}: {checks.Count} checks");
return result == "PASS" ? 0 : 1;