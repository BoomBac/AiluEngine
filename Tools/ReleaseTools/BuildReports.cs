using System.Net;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Ailu.ReleaseTools;

public static class BuildReports
{
    public static JsonObject ReadObject(string path)
    {
        return JsonNode.Parse(File.ReadAllText(path)) as JsonObject ?? throw new InvalidDataException($"Expected JSON object: {path}");
    }

    private static string Text(JsonObject value, string key) => value[key]?.GetValue<string>() ?? "";
    private static long? Number(JsonObject value, string key)
    {
        if (value[key] is null) return null;
        var number = value[key]!.GetValue<long>();
        return number >= 0 ? number : throw new InvalidDataException($"Negative {key}");
    }
    private static void RejectLink(string path)
    {
        for (var item = new FileInfo(Path.GetFullPath(path)) as FileSystemInfo; item is not null; item = new DirectoryInfo(item.FullName).Parent)
            if ((item.Attributes & FileAttributes.ReparsePoint) != 0) throw new InvalidDataException($"Linked input is not supported: {path}");
    }
    private static Dictionary<string, long> Scan(string root, CancellationToken cancellation)
    {
        RejectLink(root);
        var result = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase);
        var pending = new Stack<string>();
        pending.Push(root);
        while (pending.TryPop(out var directory))
        {
            cancellation.ThrowIfCancellationRequested();
            foreach (var path in Directory.EnumerateFileSystemEntries(directory))
            {
                cancellation.ThrowIfCancellationRequested();
                var attributes = File.GetAttributes(path);
                if ((attributes & FileAttributes.ReparsePoint) != 0) throw new InvalidDataException($"Linked package entry: {path}");
                if ((attributes & FileAttributes.Directory) != 0) pending.Push(path);
                else result.Add(Path.GetRelativePath(root, path).Replace('\\', '/'), new FileInfo(path).Length);
            }
        }
        return result;
    }
    private static long FileBytes(Dictionary<string, long> files, string path)
    {
        if (string.IsNullOrWhiteSpace(path) || path.Contains('\\') || path.Contains(':') || path.StartsWith('/') ||
            path.Split('/').Any(part => part is ".." or "." or "")) throw new InvalidDataException($"Unsafe manifest path: {path}");
        return files.TryGetValue("Data/" + path, out var size) ? size : throw new InvalidDataException($"Missing manifest payload: {path}");
    }

    // Producer report/manifest are read-only. Logical asset bytes intentionally count each asset's attributed files;
    // physical_package_bytes counts every on-disk file once, including binaries and reports.
    public static JsonObject Summarize(string report_path, string? package_path = null, CancellationToken cancellation = default)
    {
        cancellation.ThrowIfCancellationRequested();
        var report = ReadObject(report_path);
        if (report["schema"]?.GetValue<int>() != 1) throw new InvalidDataException("Unsupported build report schema");
        var stages = new JsonArray();
        if (report["stages"] is JsonArray source_stages)
            foreach (var stage_node in source_stages)
            {
                var stage = stage_node as JsonObject ?? throw new InvalidDataException("Invalid report stage");
                stages.Add(new JsonObject { ["name"] = stage["name"]?.DeepClone(), ["success"] = stage["success"]?.DeepClone(),
                    ["completed"] = Number(stage, "completed"), ["total"] = Number(stage, "total"),
                    ["duration_ms"] = Number(stage, "durationMs"), ["message"] = stage["message"]?.DeepClone() });
            }
        else if (report["stages"] is not null) throw new InvalidDataException("stages must be an array");
        var summary = new JsonObject {
            ["schema"] = 1, ["kind"] = "ailu.release.summary", ["source_report"] = Path.GetFullPath(report_path),
            ["command"] = report["command"]?.DeepClone(), ["package_attribution"] = null,
            ["build_id"] = report["buildId"]?.DeepClone(), ["project"] = report["project"]?.DeepClone(), ["profile"] = report["profile"]?.DeepClone(),
            ["success"] = report["success"]?.DeepClone(), ["exit_code"] = report["exitCode"]?.DeepClone(),
            ["asset_count"] = Number(report, "assetCount"), ["cooked_count"] = Number(report, "cookedCount"),
            ["cache_hit_count"] = Number(report, "cacheHitCount"), ["duration_ms"] = Number(report, "durationMs"),
            ["stages"] = report["stages"] is null ? null : stages, ["diagnostics"] = report["diagnostics"]?.DeepClone(),
            ["physical_package_bytes"] = null, ["physical_file_count"] = null, ["assets"] = null, ["types"] = null,
            ["logical_asset_file_bytes"] = null, ["manifest_build_id"] = null };
        package_path ??= Text(report, "package");
        summary["package"] = package_path;
        if (string.IsNullOrWhiteSpace(package_path)) return summary;
        package_path = Path.GetFullPath(package_path);
        var files = Scan(package_path, cancellation);
        summary["physical_package_bytes"] = files.Values.Sum();
        summary["physical_file_count"] = files.Count;
        var manifest_path = Path.Combine(package_path, "Data", "manifest.json");
        var manifest = ReadObject(manifest_path);
        if (manifest["version"]?.GetValue<int>() != 1) throw new InvalidDataException("Unsupported manifest version");
        var report_id = Text(report, "buildId");
        var manifest_id = Text(manifest, "buildId");
        var is_build = Text(report, "command") == "build";
        if (is_build && report_id.Length > 0 && manifest_id.Length > 0 && report_id != manifest_id)
            throw new InvalidDataException($"Package no longer belongs to this build report: report={report_id}, manifest={manifest_id}");
        summary["manifest_build_id"] = manifest_id;
        summary["package_attribution"] = is_build ? report_id.Length > 0 && manifest_id.Length > 0 ? "build-id-matched" : "unverified-build-id"
            : "measured-package-only";
        if (manifest["assets"] is not JsonArray source_assets) throw new InvalidDataException("Manifest assets must be an array");
        var assets = new JsonArray();
        var identifiers = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var type_bytes = new SortedDictionary<string, (long count, long bytes)>(StringComparer.Ordinal);
        long logical_bytes = 0;
        foreach (var node in source_assets)
        {
            cancellation.ThrowIfCancellationRequested();
            var asset = node as JsonObject ?? throw new InvalidDataException("Invalid manifest asset");
            var guid = Text(asset, "guid");
            if (string.IsNullOrWhiteSpace(guid) || !identifiers.Add(guid)) throw new InvalidDataException("Missing or duplicate asset GUID");
            var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            if (asset["files"] is JsonArray asset_files)
                foreach (var file in asset_files) paths.Add(Text(file as JsonObject ?? throw new InvalidDataException("Invalid asset file"), "path"));
            else paths.Add(Text(asset, "payload"));
            var bytes = paths.Sum(path => FileBytes(files, path));
            var type = Text(asset, "type");
            assets.Add(new JsonObject { ["guid"] = guid, ["type"] = type, ["logical_path"] = Text(asset, "logicalPath"), ["file_bytes"] = bytes });
            var previous = type_bytes.GetValueOrDefault(type);
            type_bytes[type] = (previous.count + 1, checked(previous.bytes + bytes));
            logical_bytes = checked(logical_bytes + bytes);
        }
        var types = new JsonArray();
        foreach (var pair in type_bytes)
            types.Add(new JsonObject { ["type"] = pair.Key, ["asset_count"] = pair.Value.count, ["file_bytes"] = pair.Value.bytes });
        summary["assets"] = assets;
        summary["types"] = types;
        summary["logical_asset_file_bytes"] = logical_bytes;
        return summary;
    }

    public static JsonObject Compare(JsonObject before, JsonObject after)
    {
        foreach (var value in new[] { before, after })
            if (value["kind"]?.GetValue<string>() != "ailu.release.summary" || value["schema"]?.GetValue<int>() != 1)
                throw new InvalidDataException("Expected S6 summary schema 1");
        var result = new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.comparison",
            ["before_build_id"] = before["build_id"]?.DeepClone(), ["after_build_id"] = after["build_id"]?.DeepClone(),
            ["same_project_profile"] = new[] { before["project"], before["profile"], after["project"], after["profile"] }.Any(value => value is null)
                ? null : JsonValue.Create(Text(before, "project") == Text(after, "project") && Text(before, "profile") == Text(after, "profile")) };
        foreach (var key in new[] { "asset_count", "cooked_count", "cache_hit_count", "physical_package_bytes", "logical_asset_file_bytes", "duration_ms" })
            result[key + "_delta"] = before[key] is null || after[key] is null ? null : after[key]!.GetValue<long>() - before[key]!.GetValue<long>();
        var differences = new JsonArray();
        if (before["assets"] is JsonArray old_assets && after["assets"] is JsonArray new_assets)
        {
            var old_map = old_assets.OfType<JsonObject>().ToDictionary(asset => Text(asset, "guid"), StringComparer.OrdinalIgnoreCase);
            var new_map = new_assets.OfType<JsonObject>().ToDictionary(asset => Text(asset, "guid"), StringComparer.OrdinalIgnoreCase);
            foreach (var guid in old_map.Keys.Union(new_map.Keys, StringComparer.OrdinalIgnoreCase).Order(StringComparer.Ordinal))
            {
                old_map.TryGetValue(guid, out var old_asset);
                new_map.TryGetValue(guid, out var new_asset);
                if (JsonNode.DeepEquals(old_asset, new_asset)) continue;
                differences.Add(new JsonObject { ["guid"] = guid, ["change"] = old_asset is null ? "added" : new_asset is null ? "removed" : "changed",
                    ["before"] = old_asset?.DeepClone(), ["after"] = new_asset?.DeepClone() });
            }
            result["assets"] = differences;
        }
        else result["assets"] = null;
        foreach (var (key, identity_key, numeric_keys) in new[] {
            ("types", "type", new[] { "asset_count", "file_bytes" }), ("stages", "name", new[] { "completed", "total", "duration_ms" }) })
        {
            if (before[key] is not JsonArray old_values || after[key] is not JsonArray new_values) { result[key] = null; continue; }
            var old_map = old_values.OfType<JsonObject>().ToDictionary(value => Text(value, identity_key), StringComparer.Ordinal);
            var new_map = new_values.OfType<JsonObject>().ToDictionary(value => Text(value, identity_key), StringComparer.Ordinal);
            var changes = new JsonArray();
            foreach (var identity in old_map.Keys.Union(new_map.Keys).Order(StringComparer.Ordinal))
            {
                old_map.TryGetValue(identity, out var old_value);
                new_map.TryGetValue(identity, out var new_value);
                var change = new JsonObject { [identity_key] = identity, ["before"] = old_value?.DeepClone(), ["after"] = new_value?.DeepClone() };
                foreach (var field in numeric_keys)
                    change[field + "_delta"] = old_value?[field] is null || new_value?[field] is null ? null :
                        new_value[field]!.GetValue<long>() - old_value[field]!.GetValue<long>();
                changes.Add(change);
            }
            result[key] = changes;
        }
        return result;
    }

    public static string Html(JsonObject value)
    {
        // No scripts or external resources; encode every input, including paths, diagnostics and asset names.
        return "<!doctype html><html lang=\"zh\"><meta charset=\"utf-8\"><title>AiluBuild Report</title>" +
            "<style>body{font:14px system-ui;max-width:1200px;margin:32px auto;padding:0 20px}pre{white-space:pre-wrap;overflow-wrap:anywhere}</style>" +
            "<h1>AiluBuild Report</h1><p>null = unavailable; logical asset bytes and physical package bytes are separate.</p><pre>" +
            WebUtility.HtmlEncode(value.ToJsonString(new JsonSerializerOptions(JsonSerializerOptions.Default) { WriteIndented = true })) + "</pre></html>";
    }
    public static void WriteNew(string path, string contents)
    {
        var full_path = Path.GetFullPath(path);
        Directory.CreateDirectory(Path.GetDirectoryName(full_path)!);
        var temporary = Path.Combine(Path.GetDirectoryName(full_path)!, ".ailu-" + Guid.NewGuid().ToString("N") + ".tmp");
        try
        {
            using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            using (var writer = new StreamWriter(stream, new UTF8Encoding(false))) writer.Write(contents);
            File.Move(temporary, full_path, overwrite: false);
        }
        finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }
    public static void WritePair(string output, JsonObject value)
    {
        if (Path.Exists(output) || Path.Exists(output + ".html")) throw new IOException("Output exists; choose a fresh path");
        WriteNew(output, value.ToJsonString(new JsonSerializerOptions(JsonSerializerOptions.Default) { WriteIndented = true }));
        try { WriteNew(output + ".html", Html(value)); }
        catch (Exception error)
        {
            try { File.Delete(output); }
            catch (Exception cleanup_error) when (cleanup_error is IOException or UnauthorizedAccessException)
            {
                throw new IOException($"PARTIAL_OUTPUT: JSON remains at {Path.GetFullPath(output)}; " +
                    $"HTML failed: {error.Message}; cleanup: {cleanup_error.Message}", error);
            }
            throw;
        }
    }

    public static string Record(JsonObject summary, string history_root)
    {
        var identity = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(summary.ToJsonString()))).ToLowerInvariant();
        Directory.CreateDirectory(history_root);
        var path = Path.Combine(history_root, identity + ".json");
        var contents = summary.ToJsonString(new JsonSerializerOptions(JsonSerializerOptions.Default) { WriteIndented = true });
        try { WriteNew(path, contents); }
        catch (IOException) when (File.Exists(path)) {
            if (File.ReadAllText(path) != contents) throw new InvalidDataException("History identity conflict");
        }
        return path;
    }
}