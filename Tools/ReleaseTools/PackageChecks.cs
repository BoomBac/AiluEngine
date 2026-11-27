using System.Diagnostics;
using System.Reflection.PortableExecutable;
using System.Text;
using System.Text.Json.Nodes;

namespace Ailu.ReleaseTools;

public static class PackageChecks
{
    public static string SafePath(string root, string relative)
    {
        if (string.IsNullOrWhiteSpace(relative) || relative.Contains(':') || relative.Contains('\\') || relative.StartsWith('/') ||
            relative.Split('/').Any(part => part is "" or "." or "..")) throw new InvalidDataException($"Unsafe relative path: {relative}");
        var path = Path.GetFullPath(Path.Combine(root, relative));
        if (!path.StartsWith(Path.TrimEndingDirectorySeparator(Path.GetFullPath(root)) + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException($"Path escapes root: {relative}");
        return path;
    }

    public static void RejectLinks(string path)
    {
        for (var item = (File.Exists(path) ? (FileSystemInfo)new FileInfo(Path.GetFullPath(path)) : new DirectoryInfo(Path.GetFullPath(path))) as
            FileSystemInfo; item is not null; item = item.Parent())
            if (item.Exists && (item.Attributes & FileAttributes.ReparsePoint) != 0) throw new InvalidDataException($"Linked path: {path}");
    }

    public static List<string> Files(string root)
    {
        RejectLinks(root);
        if (!Directory.Exists(root)) throw new DirectoryNotFoundException(root);
        var files = new List<string>();
        var pending = new Stack<string>(); pending.Push(root);
        while (pending.TryPop(out var directory))
            foreach (var path in Directory.EnumerateFileSystemEntries(directory))
            {
                var attributes = File.GetAttributes(path);
                if ((attributes & FileAttributes.ReparsePoint) != 0) throw new InvalidDataException($"Linked entry: {path}");
                if ((attributes & FileAttributes.Directory) != 0) pending.Push(path); else files.Add(path);
            }
        return files.Order(StringComparer.Ordinal).ToList();
    }

    // Import names come from PE metadata, never from PATH or a developer SDK search.
    public static string[] Imports(string path)
    {
        using var stream = File.OpenRead(path);
        using var pe = new PEReader(stream);
        var header = pe.PEHeaders;
        if (header.CoffHeader.Machine != System.Reflection.PortableExecutable.Machine.Amd64 || header.PEHeader is null)
            throw new InvalidDataException($"Expected Windows x64 PE: {path}");
        var directory = header.PEHeader.ImportTableDirectory;
        if (directory.Size == 0) return [];
        var data = pe.GetSectionData(directory.RelativeVirtualAddress).GetContent();
        var result = new List<string>();
        for (var offset = 0; offset + 20 <= data.Length; offset += 20)
        {
            var name_rva = BitConverter.ToInt32(data.AsSpan(offset + 12, 4));
            if (name_rva == 0) return result.Distinct(StringComparer.OrdinalIgnoreCase).Order(StringComparer.Ordinal).ToArray();
            var name = pe.GetSectionData(name_rva).GetContent();
            var end = name.IndexOf((byte)0);
            if (end <= 0 || end > 256) throw new InvalidDataException("Invalid PE import name");
            var value = Encoding.ASCII.GetString(name.AsSpan(0, end));
            if (Path.GetFileName(value) != value || value.Contains('/') || value.Contains('\\')) throw new InvalidDataException("Unsafe PE dependency");
            result.Add(value);
        }
        throw new InvalidDataException("Unterminated PE import table");
    }

    public static JsonObject Inspect(string package)
    {
        package = Path.TrimEndingDirectorySeparator(Path.GetFullPath(package));
        var files = Files(package);
        foreach (var path in files)
        {
            var parts = Path.GetRelativePath(package, path).Replace('\\', '/').Split('/');
            if (parts.Any(part => part.Equals(".git", StringComparison.OrdinalIgnoreCase) || part.Equals("obj", StringComparison.OrdinalIgnoreCase)) ||
                new[] { ".cpp", ".cs", ".csproj", ".vcxproj", ".sln", ".ailuproject" }.Contains(Path.GetExtension(path), StringComparer.OrdinalIgnoreCase))
                throw new InvalidDataException($"Development source/project excluded: {path}");
        }
        var config = BuildReports.ReadObject(Path.Combine(package, "player.json"));
        if (config["version"]?.GetValue<int>() != 1 || config["assetMode"]?.GetValue<string>() != "manifest_v1")
            throw new InvalidDataException("Expected Player manifest_v1 config version 1");
        foreach (var key in new[] { "manifest", "engineRoot", "projectRoot" }) SafePath(package, config[key]?.GetValue<string>() ?? "");
        if (config["userDataRoot"] is JsonValue user && !string.IsNullOrEmpty(user.GetValue<string>()))
            throw new InvalidDataException("Published package must not embed a machine-specific userDataRoot; use a private run copy");
        var manifest_path = SafePath(package, config["manifest"]!.GetValue<string>());
        var data_root = Path.GetDirectoryName(manifest_path)!;
        var manifest = BuildReports.ReadObject(manifest_path);
        if (manifest["version"]?.GetValue<int>() != 1 || manifest["platform"]?.GetValue<string>() != "windows_x64" || manifest["assets"] is not JsonArray
            assets)
            throw new InvalidDataException("Unsupported Manifest version/platform/assets");
        var guids = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var asset in assets.OfType<JsonObject>())
            if (!Guid.TryParse(asset["guid"]?.GetValue<string>(), out var guid) || guid == Guid.Empty || !guids.Add(guid.ToString()))
                throw new InvalidDataException("Invalid/duplicate asset GUID");
        var startup = manifest["startupSceneGuid"]?.GetValue<string>() ?? "";
        if (guids.Count != assets.Count || !guids.Contains(startup)) throw new InvalidDataException("Startup scene is not a declared asset");
        var declared = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        void InspectNode(JsonNode? node)
        {
            if (node is JsonObject item)
            {
                if (item["path"] is JsonValue value && item["size"] is not null && item["hash"] is not null)
                {
                    var relative = value.GetValue<string>();
                    var file = SafePath(data_root, relative);
                    if (!File.Exists(file) || new FileInfo(file).Length != item["size"]!.GetValue<long>()) throw new
                        InvalidDataException($"Missing/size mismatch: {relative}");
                    declared.Add(relative);
                }
                foreach (var pair in item) InspectNode(pair.Value);
            }
            else if (node is JsonArray array) foreach (var child in array) InspectNode(child);
        }
        InspectNode(manifest);
        var binaries = new JsonArray();
        var external = new SortedSet<string>(StringComparer.OrdinalIgnoreCase);
        var missing = new SortedSet<string>(StringComparer.OrdinalIgnoreCase);
        var system_names = new HashSet<string>(new[] { "KERNEL32.dll", "USER32.dll", "GDI32.dll", "ADVAPI32.dll", "SHELL32.dll", "ole32.dll", "OLEAUT32.dll",
            "COMDLG32.dll", "COMCTL32.dll", "WS2_32.dll", "WINMM.dll", "VERSION.dll", "IMM32.dll", "DWMAPI.dll", "SHLWAPI.dll", "PSAPI.dll", "bcrypt.dll",
            "CRYPT32.dll", "SETUPAPI.dll", "dbghelp.dll", "d3d12.dll", "dxgi.dll", "dxguid.dll", "d3dcompiler_47.dll", "ntdll.dll", "UCRTBASE.dll",
                "ucrtbased.dll" }, StringComparer.OrdinalIgnoreCase);
        foreach (var binary in files.Where(path => string.Equals(Path.GetDirectoryName(path), package, StringComparison.OrdinalIgnoreCase) &&
            Path.GetExtension(path).ToLowerInvariant() is ".exe" or ".dll"))
        {
            var imports = Imports(binary);
            foreach (var name in imports)
                if (!files.Any(file => string.Equals(Path.GetDirectoryName(file), package, StringComparison.OrdinalIgnoreCase) &&
                    Path.GetFileName(file).Equals(name, StringComparison.OrdinalIgnoreCase)))
                {
                    if (system_names.Contains(name) || name.StartsWith("api-ms-", StringComparison.OrdinalIgnoreCase) || name.StartsWith("ext-ms-",
                        StringComparison.OrdinalIgnoreCase) ||
                        name.StartsWith("MSVCP", StringComparison.OrdinalIgnoreCase) || name.StartsWith("VCRUNTIME", StringComparison.OrdinalIgnoreCase)
                            || name.StartsWith("MSVCR", StringComparison.OrdinalIgnoreCase) || name.StartsWith("VCOMP",
                            StringComparison.OrdinalIgnoreCase)) external.Add(name);
                    else missing.Add(name);
                }
            binaries.Add(new JsonObject { ["path"] = Path.GetFileName(binary), ["imports"] = new JsonArray(imports.Select(name =>
                (JsonNode?)JsonValue.Create(name)).ToArray()) });
        }
        if (!File.Exists(Path.Combine(package, "Player.exe"))) throw new InvalidDataException("Missing Player.exe");
        if (missing.Count > 0) throw new InvalidDataException("Missing packaged dependencies: " + string.Join(", ", missing));
        return new JsonObject { ["schema"] = 1, ["kind"] = "ailu.release.verification", ["static_checks"] = "PASS", ["package"] = package,
            ["build_id"] = manifest["buildId"]?.DeepClone(), ["declared_files"] = declared.Count, ["physical_files"] = files.Count,
            ["source_exclusion"] = "PASS; runtime HLSL/header dependencies are retained", ["binaries"] = binaries,
            ["external_dependencies"] = new JsonArray(external.Select(name => (JsonNode?)JsonValue.Create(name)).ToArray()),
            ["requirements"] = "Windows x64, D3D12-compatible GPU/driver; Debug CRT imports require the matching developer runtime. " +
                "Static checks do not certify a clean machine.",
            ["source_path_metadata"] = File.Exists(Path.Combine(package, "stage-plan.json")) ?
                "stage-plan.json contains producer source paths; exclude from distribution" : null,
            ["authoritative_hash_verification"] = "NOT_RUN", ["runtime"] = "NOT_RUN", ["visual"] = "USER_SKIPPED" };
    }

    private static FileSystemInfo? Parent(this FileSystemInfo item) => item is DirectoryInfo directory ? directory.Parent : new
        FileInfo(item.FullName).Directory;

    public static int Verify(string package, string build_tool, string output)
    {
        output = Path.GetFullPath(output);
        if (new[] { output, output + ".html", output + ".producer.json", output + ".stdout.log", output + ".stderr.log" }.Any(Path.Exists))
            throw new IOException("Choose fresh verification outputs");
        RejectLinks(build_tool);
        var result = Inspect(package);
        Directory.CreateDirectory(Path.GetDirectoryName(output)!);
        var start = new ProcessStartInfo(Path.GetFullPath(build_tool)) { UseShellExecute = false, CreateNoWindow = true,
            WorkingDirectory = Path.GetDirectoryName(output)!, RedirectStandardOutput = true, RedirectStandardError = true };
        foreach (var argument in new[] { "verify", "--package", Path.GetFullPath(package), "--report", output + ".producer.json", "--events=jsonl" })
            start.ArgumentList.Add(argument);
        using var process = Process.Start(start) ?? throw new IOException("Could not start AiluBuild verify");
        var stdout = process.StandardOutput.ReadToEndAsync(); var stderr = process.StandardError.ReadToEndAsync();
        if (!process.WaitForExit(120000)) { process.Kill(entireProcessTree: true); process.WaitForExit(); throw new
            IOException("Owned verifier timed out after 120s"); }
        BuildReports.WriteNew(output + ".stdout.log", stdout.GetAwaiter().GetResult());
        BuildReports.WriteNew(output + ".stderr.log", stderr.GetAwaiter().GetResult());
        var report = BuildReports.ReadObject(output + ".producer.json");
        var passed = process.ExitCode == 0 && report["success"]?.GetValue<bool>() == true && report["exitCode"]?.GetValue<int>() == 0;
        result["authoritative_hash_verification"] = passed ? "PASS" : "FAIL";
        result["producer_exit_code"] = process.ExitCode;
        result["producer_report"] = output + ".producer.json";
        result["command"] = new JsonArray(start.ArgumentList.Select(value => (JsonNode?)JsonValue.Create(value)).ToArray());
        BuildReports.WritePair(output, result);
        return passed ? 0 : 4;
    }
}
