using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.RegularExpressions;

namespace Ailu.ReleaseTools;

public static class Distribution
{
    private const string kOwnerFile = ".ailu-install-owner.json";
    private const string kInventoryFile = ".ailu-release-inventory.json";
    private static readonly JsonSerializerOptions sJson = new(JsonSerializerOptions.Default) { WriteIndented = true };
    private sealed class TargetLease : IDisposable
    {
        private readonly Mutex _mutex;
        public TargetLease(string target)
        {
            var identity = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes(target.ToUpperInvariant())));
            _mutex = new Mutex(false, @"Local\Ailu.ReleaseTools.Install." + identity);
            var acquired = false;
            try { acquired = _mutex.WaitOne(0); }
            catch (AbandonedMutexException) { acquired = true; } // State is validated again under the acquired lock.
            if (!acquired) { _mutex.Dispose(); throw new IOException($"INSTALL_BUSY: {target}; retry after the other release operation finishes"); }
        }
        public void Dispose() { _mutex.ReleaseMutex(); _mutex.Dispose(); }
    }
    private static string Hash(string path) { using var input = File.OpenRead(path); return Convert.ToHexString(SHA256.HashData(input)); }
    private static string Root(string path)
    {
        var root = Path.TrimEndingDirectorySeparator(Path.GetFullPath(path));
        if (string.Equals(root, Path.TrimEndingDirectorySeparator(Path.GetPathRoot(root)!), StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("An installation cannot be a filesystem root");
        PackageChecks.RejectLinks(root);
        return root;
    }
    private static bool Within(string root, string path) => string.Equals(root, path, StringComparison.OrdinalIgnoreCase) ||
        path.StartsWith(root + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase);
    private static void FreshOutput(string output, params string[] inputs)
    {
        output = Path.GetFullPath(output);
        if (Path.Exists(output) || Path.Exists(output + ".html")) throw new IOException("Choose fresh outputs");
        PackageChecks.RejectLinks(output);
        if (inputs.Any(input => Within(Root(input), output))) throw new InvalidDataException("Output must be outside input/installation trees");
    }
    private static Dictionary<string, string> Payload(string package) => PackageChecks.Files(package)
        .Where(path => !new[] { "stage-plan.json", "FileAppender_log.txt", kOwnerFile, kInventoryFile }.Contains(Path.GetRelativePath(package, path),
            StringComparer.OrdinalIgnoreCase))
        .ToDictionary(path => Path.GetRelativePath(package, path).Replace('\\', '/'), path => path, StringComparer.OrdinalIgnoreCase);
    private static JsonArray Inventory(Dictionary<string, string> files) => new(files.OrderBy(pair => pair.Key, StringComparer.Ordinal).Select(pair =>
        (JsonNode?)new JsonObject { ["path"] = pair.Key, ["bytes"] = new FileInfo(pair.Value).Length, ["sha256"] = Hash(pair.Value) }).ToArray());
    private static void CopyChecked(string source, string destination, string hash)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(destination)!);
        File.Copy(source, destination, overwrite: false);
        if (Hash(destination) != hash) throw new IOException($"Source changed or copy failed: {source}");
    }
    private static void CleanFresh(string path, string parent, string generated_name)
    {
        if (!string.Equals(Directory.GetParent(path)?.FullName, parent, StringComparison.OrdinalIgnoreCase) || Path.GetFileName(path) != generated_name)
            throw new IOException($"PARTIAL_OUTPUT: unsafe cleanup target retained: {path}");
        PackageChecks.Files(path); // Reject links introduced anywhere in this freshly created tree before recursive removal.
        Directory.Delete(path, recursive: true);
    }
    private static void RequireVerified(string package, string build_tool, string output)
    {
        if (PackageChecks.Verify(package, build_tool, output + ".verification.json") != 0)
            throw new InvalidDataException("Authoritative package verification failed; installation/archive unchanged");
    }
    private static JsonObject Owner(string target)
    {
        var owner = BuildReports.ReadObject(Path.Combine(target, kOwnerFile));
        if (owner["schema"]?.GetValue<int>() != 1 || owner["kind"]?.GetValue<string>() != "ailu.release.install" ||
            !Guid.TryParse(owner["installation_id"]?.GetValue<string>(), out _) || owner["files"] is not JsonArray files)
            throw new InvalidDataException("Expected a ReleaseTools owner-marked installation");
        var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var file in files)
        {
            var relative = file?["path"]?.GetValue<string>() ?? "";
            PackageChecks.SafePath(target, relative);
            var hash = file?["sha256"]?.GetValue<string>() ?? "";
            if (relative.Equals(kOwnerFile, StringComparison.OrdinalIgnoreCase) || !paths.Add(relative) ||
                !Regex.IsMatch(hash, "^[A-Fa-f0-9]{64}$")) throw new InvalidDataException("Invalid install ownership record");
        }
        return owner;
    }

    public static JsonObject Install(string package, string build_tool, string target, string output)
    {
        package = Root(package); target = Root(target); FreshOutput(output, package, target);
        if (Within(package, target) || Within(target, package)) throw new InvalidDataException("Package and installation must be separate trees");
        using var operation = new TargetLease(target);
        var previous = Directory.Exists(target) ? Owner(target) : null;
        if (File.Exists(target)) throw new IOException("Installation target is a file");
        RequireVerified(package, build_tool, output);
        var payload = Payload(package);
        var inventory = Inventory(payload);
        var users = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        var old_hashes = previous is null ? null : PackageChecks.Files(target).ToDictionary(path => path, Hash, StringComparer.OrdinalIgnoreCase);
        if (previous is not null)
        {
            var owned = previous["files"]!.AsArray().ToDictionary(node => node!["path"]!.GetValue<string>(),
                node => node!["sha256"]!.GetValue<string>(), StringComparer.OrdinalIgnoreCase);
            foreach (var path in PackageChecks.Files(target))
            {
                var relative = Path.GetRelativePath(target, path).Replace('\\', '/');
                if (relative.Equals(kOwnerFile, StringComparison.OrdinalIgnoreCase)) continue;
                if (owned.TryGetValue(relative, out var hash) && Hash(path).Equals(hash, StringComparison.OrdinalIgnoreCase)) continue;
                if (payload.ContainsKey(relative)) throw new IOException($"User/modified file conflicts with new release: {relative}");
                users.Add(relative, path);
            }
        }
        var parent = Directory.GetParent(target)!.FullName;
        Directory.CreateDirectory(parent);
        var stage_name = ".ailu-install-stage-" + Guid.NewGuid().ToString("N");
        var stage = Path.Combine(parent, stage_name);
        var backup = target + ".previous-" + Guid.NewGuid().ToString("N");
        var old_moved = false; var committed = false;
        Directory.CreateDirectory(stage);
        try
        {
            foreach (var item in inventory)
            {
                var relative = item!["path"]!.GetValue<string>();
                CopyChecked(payload[relative], PackageChecks.SafePath(stage, relative), item["sha256"]!.GetValue<string>());
            }
            foreach (var user in users) CopyChecked(user.Value, PackageChecks.SafePath(stage, user.Key), Hash(user.Value));
            var owner = new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.install",
                ["installation_id"] = previous?["installation_id"]?.DeepClone() ?? JsonValue.Create(Guid.NewGuid().ToString()),
                ["build_id"] = BuildReports.ReadObject(Path.Combine(package, "Data", "manifest.json"))["buildId"]?.DeepClone(), ["files"] = inventory };
            BuildReports.WriteNew(Path.Combine(stage, kOwnerFile), owner.ToJsonString(sJson));
            if (previous is not null)
            {
                var current = PackageChecks.Files(target);
                if (current.Count != old_hashes!.Count || current.Any(path => !old_hashes.TryGetValue(path, out var hash) || Hash(path) != hash))
                    throw new IOException("Installation changed during staging; retry after closing its writers");
                Directory.Move(target, backup); old_moved = true;
            }
            Directory.Move(stage, target); committed = true;
            return new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.install.result", ["result"] = "PASS", ["target"] = target,
                ["installed_files"] = inventory.Count, ["preserved_user_files"] = users.Count,
                ["previous_installation"] = old_moved ? backup : null, ["rollback"] = old_moved ?
                    "Previous owner-marked tree retained for explicit recovery" : null };
        }
        catch (Exception error)
        {
            if (old_moved && !Directory.Exists(target))
            {
                try { Directory.Move(backup, target); old_moved = false; }
                catch (Exception rollback_error) { throw new IOException($"PARTIAL_INSTALL: previous tree at {backup}; rollback: {rollback_error.Message}", error); }
            }
            if (old_moved) throw new IOException($"PARTIAL_INSTALL: target changed concurrently; previous tree retained at {backup}", error);
            throw;
        }
        finally
        {
            if (!committed && Directory.Exists(stage))
            {
                try { CleanFresh(stage, parent, stage_name); }
                catch (Exception cleanup_error) { throw new IOException($"PARTIAL_INSTALL_STAGE: {stage}; {cleanup_error.Message}", cleanup_error); }
            }
        }
    }

    public static JsonObject Uninstall(string target, string output)
    {
        target = Root(target); FreshOutput(output, target);
        using var operation = new TargetLease(target);
        var owner = Owner(target); PackageChecks.Files(target);
        var preserved = new JsonArray(); var removed = new JsonArray();
        try
        {
            foreach (var file in owner["files"]!.AsArray())
            {
                var relative = file!["path"]!.GetValue<string>(); var path = PackageChecks.SafePath(target, relative);
                if (!File.Exists(path)) continue;
                if (!Hash(path).Equals(file["sha256"]!.GetValue<string>(), StringComparison.OrdinalIgnoreCase)) { preserved.Add(JsonValue.Create(relative));
                    continue; }
                File.Delete(path); removed.Add(JsonValue.Create(relative)); // Only matching bytes in the explicit owner manifest.
            }
            File.Delete(Path.Combine(target, kOwnerFile));
            foreach (var directory in Directory.GetDirectories(target, "*", SearchOption.AllDirectories).OrderByDescending(path => path.Length))
                if (!Directory.EnumerateFileSystemEntries(directory).Any()) Directory.Delete(directory);
            if (!Directory.EnumerateFileSystemEntries(target).Any()) Directory.Delete(target);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            var owner_retained = File.Exists(Path.Combine(target, kOwnerFile));
            throw new IOException($"PARTIAL_UNINSTALL: {target}; owner_retained={owner_retained}; " +
                "only unchanged owned files were eligible for deletion. If the owner remains, correct the error and retry. " + error.Message, error);
        }
        return new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.uninstall", ["target"] = target, ["removed"] = removed,
            ["preserved_modified_managed_files"] = preserved, ["user_files"] = "Unlisted files retained; only empty directories removed" };
    }

    public static JsonObject Archive(string package, string build_tool, string output)
    {
        package = Root(package); FreshOutput(output, package); RequireVerified(package, build_tool, output);
        var payload = Payload(package); var files = Inventory(payload);
        var inventory = new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.portable", ["files"] = files,
            ["excluded"] = "stage-plan.json and local FileAppender_log.txt; no global installation", ["external_dependencies"] =
                PackageChecks.Inspect(package)["external_dependencies"]!.DeepClone() };
        WriteZip(output, zip =>
        {
            foreach (var item in files)
            {
                var relative = item!["path"]!.GetValue<string>();
                var entry = zip.CreateEntry(relative, CompressionLevel.Fastest); entry.LastWriteTime = new DateTimeOffset(2000, 1, 1, 0, 0, 0, TimeSpan.Zero);
                using (var stream = entry.Open()) using (var input = File.OpenRead(payload[relative])) input.CopyTo(stream);
                if (Hash(payload[relative]) != item["sha256"]!.GetValue<string>()) throw new IOException("Package changed during archive");
            }
            ZipText(zip, kInventoryFile, inventory.ToJsonString(sJson));
        });
        return new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.archive", ["path"] = Path.GetFullPath(output),
            ["files"] = files.Count, ["bytes"] = new FileInfo(output).Length, ["sha256"] = Hash(output) };
    }

    public static JsonObject ProjectExport(string project_file, string output)
    {
        project_file = Path.GetFullPath(project_file); PackageChecks.RejectLinks(project_file);
        var root = Path.GetDirectoryName(project_file)!; FreshOutput(output, root);
        var descriptor = BuildReports.ReadObject(project_file);
        var paths = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { [Path.GetFileName(project_file)] = project_file };
        foreach (var field in new[] { "_asset_directory", "_config_directory" })
        {
            var relative = descriptor[field]?.GetValue<string>() ?? throw new InvalidDataException($"Missing project directory: {field}");
            var directory = PackageChecks.SafePath(root, relative.Replace('\\', '/'));
            foreach (var file in PackageChecks.Files(directory)) paths.Add(Path.GetRelativePath(root, file).Replace('\\', '/'), file);
        }
        return new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.project-export", ["project"] = Path.GetFileName(project_file),
            ["files"] = Inventory(paths), ["excluded"] = "Library, Intermediate, Saved, Build, .ailu sessions and developer/global configuration" };
    }

    private static string Redact(string text, string[] roots)
    {
        foreach (var root in roots.Where(root => root.Length > 0).OrderByDescending(root => root.Length))
        {
            text = text.Replace(root, "<REDACTED_ROOT>", StringComparison.OrdinalIgnoreCase);
            text = text.Replace(root.Replace('\\', '/'), "<REDACTED_ROOT>", StringComparison.OrdinalIgnoreCase);
            text = text.Replace(root.Replace("\\", "\\\\"), "<REDACTED_ROOT>", StringComparison.OrdinalIgnoreCase);
        }
        text = Regex.Replace(text, @"(?i)[A-Z]:[\\/]+Users[\\/]+[^\\/\s""']+", "<USER_HOME>");
        text = Regex.Replace(text, @"(?im)[""']?\b(password|passwd|token|secret|api[_-]?key|authorization|cookie)\b[""']?\s*[:=]\s*[^\r\n]*", "$1=<REDACTED>");
        return Regex.Replace(text, @"\b[A-Z0-9._%+-]+@[A-Z0-9.-]+\.[A-Z]{2,}\b", "<EMAIL>", RegexOptions.IgnoreCase);
    }

    public static JsonObject CrashBundle(string request_path, string output)
    {
        request_path = Path.GetFullPath(request_path); PackageChecks.RejectLinks(request_path); FreshOutput(output);
        var request = BuildReports.ReadObject(request_path);
        if (request["schema"]?.GetValue<int>() != 1 || request["files"] is not JsonArray files || files.Count > 64)
            throw new InvalidDataException("Expected crash request schema 1 with at most 64 explicit files");
        var roots = (request["redact_roots"] as JsonArray)?.Select(node => node!.GetValue<string>()).ToArray() ?? [];
        roots = roots.Append(Environment.GetFolderPath(Environment.SpecialFolder.UserProfile)).ToArray();
        var include_dumps = request["include_unredacted_dumps"]?.GetValue<bool>() == true;
        var inputs = new List<(string path, string entry, bool dump)>(); long total = 0; var index = 0;
        var omitted = new JsonArray();
        foreach (var file in files)
        {
            var path = Path.GetFullPath(file?["path"]?.GetValue<string>() ?? throw new InvalidDataException("Missing explicit crash input"));
            PackageChecks.RejectLinks(path); var size = new FileInfo(path).Length; var extension = Path.GetExtension(path).ToLowerInvariant();
            if (!new[] { ".txt", ".log", ".json", ".dmp" }.Contains(extension)) throw new InvalidDataException("Unsupported crash input type");
            if (size > (extension == ".dmp" ? 128L : 32L) * 1024 * 1024 || (total = checked(total + size)) > 256L * 1024 * 1024)
                throw new InvalidDataException("Crash input size limit exceeded");
            if (extension == ".dmp" && !include_dumps) { omitted.Add(new JsonObject { ["name"] = Path.GetFileName(path), ["bytes"] = size, ["reason"] =
                "Raw minidumps cannot be reliably redacted; excluded by default" }); continue; }
            var entry = $"{index++:D3}-" + Path.GetFileName(path) + (extension == ".dmp" ? "" : ".redacted.txt");
            PackageChecks.SafePath(Path.GetTempPath(), entry); // Validate archive basename only; no temporary output here.
            inputs.Add((path, entry, extension == ".dmp"));
        }
        var environment = new JsonObject();
        foreach (var key in new[] { "engine_version", "build_id", "os_version", "gpu_name", "driver_version" })
            if (request["environment"]?[key] is JsonValue value) environment[key] = Redact(value.GetValue<string>(), roots);
        var result = new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.crash-bundle", ["included_files"] = inputs.Count,
            ["omitted"] = omitted, ["environment"] = environment, ["contains_unredacted_dump"] = inputs.Any(input => input.dump),
            ["manual_review_required"] = true, ["network"] = "No upload or telemetry; sharing is a separate manual user action" };
        WriteZip(output, zip =>
        {
            foreach (var input in inputs)
            {
                if (!input.dump) ZipText(zip, "logs/" + input.entry, Redact(File.ReadAllText(input.path), roots));
                else { var entry = zip.CreateEntry("unredacted-dumps/" + input.entry); using var stream = entry.Open(); using var source =
                    File.OpenRead(input.path); source.CopyTo(stream); }
            }
            ZipText(zip, "bundle.json", result.ToJsonString(sJson));
            ZipText(zip, "REVIEW-BEFORE-SHARING.txt", "Offline diagnostic bundle. Text redaction is best effort: " +
                "inspect every entry before manually sharing. " +
                "Raw dumps may contain arbitrary memory and secrets and are included only with explicit opt-in. " +
                "No crash handler or network service is installed.");
        });
        result["path"] = Path.GetFullPath(output); result["sha256"] = Hash(output); return result;
    }

    private static void ZipText(ZipArchive zip, string name, string text)
    {
        var entry = zip.CreateEntry(name, CompressionLevel.Fastest); entry.LastWriteTime = new DateTimeOffset(2000, 1, 1, 0, 0, 0, TimeSpan.Zero);
        using var writer = new StreamWriter(entry.Open(), new UTF8Encoding(false)); writer.Write(text);
    }
    private static void WriteZip(string output, Action<ZipArchive> write)
    {
        output = Path.GetFullPath(output); Directory.CreateDirectory(Path.GetDirectoryName(output)!);
        var temporary = output + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            using (var stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
            using (var zip = new ZipArchive(stream, ZipArchiveMode.Create)) write(zip);
            File.Move(temporary, output, overwrite: false);
        }
        finally { if (File.Exists(temporary)) File.Delete(temporary); }
    }
}
