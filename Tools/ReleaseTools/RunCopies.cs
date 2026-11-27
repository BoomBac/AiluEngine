using System.Text.Json;

namespace Ailu.ReleaseTools;

public static class RunCopies
{
    public static string Prepare(string package, string run_root, CancellationToken cancellation = default)
    {
        cancellation.ThrowIfCancellationRequested();
        package = Path.GetFullPath(package);
        run_root = Path.TrimEndingDirectorySeparator(Path.GetFullPath(run_root));
        var relative = Path.GetRelativePath(package, run_root);
        if (!Path.IsPathRooted(relative) && relative != ".." && !relative.StartsWith(".." + Path.DirectorySeparatorChar, StringComparison.Ordinal))
            throw new InvalidDataException("Run copy must be outside the published package");
        var config = BuildReports.ReadObject(Path.Combine(package, "player.json"));
        if (config["version"]?.GetValue<int>() != 1) throw new InvalidDataException("Unsupported Player launch config");
        foreach (var root in new[] { package, run_root })
            for (var parent = new DirectoryInfo(root); parent is not null; parent = parent.Parent)
                if (parent.Exists && (parent.Attributes & FileAttributes.ReparsePoint) != 0) throw new InvalidDataException("Linked root is unsupported");
        var run = Path.Combine(run_root, Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(run);
        try
        {
            var pending = new Stack<string>();
            pending.Push(package);
            while (pending.TryPop(out var directory))
                foreach (var entry in Directory.EnumerateFileSystemEntries(directory))
                {
                    cancellation.ThrowIfCancellationRequested();
                    var attributes = File.GetAttributes(entry);
                    if ((attributes & FileAttributes.ReparsePoint) != 0) throw new InvalidDataException($"Linked package entry: {entry}");
                    var destination = Path.Combine(run, Path.GetRelativePath(package, entry));
                    if ((attributes & FileAttributes.Directory) != 0) { Directory.CreateDirectory(destination); pending.Push(entry); }
                    else File.Copy(entry, destination, overwrite: false);
                }
            cancellation.ThrowIfCancellationRequested();
            config["userDataRoot"] = Path.Combine(run, "UserData");
            var temporary = Path.Combine(run, "player.json.run.tmp");
            BuildReports.WriteNew(temporary, config.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
            File.Move(temporary, Path.Combine(run, "player.json"), overwrite: true);
            return run;
        }
        catch (Exception error)
        {
            try
            {
                if (!string.Equals(Directory.GetParent(run)?.FullName, run_root, StringComparison.OrdinalIgnoreCase) ||
                    (File.GetAttributes(run) & FileAttributes.ReparsePoint) != 0) throw new IOException("Unsafe cleanup target");
                Directory.Delete(run, recursive: true); // Only this call's fresh GUID directory, checked against its explicit root.
            }
            catch (Exception cleanup_error) when (cleanup_error is IOException or UnauthorizedAccessException)
            {
                throw new IOException($"PARTIAL_RUN_COPY: {run}; {error.Message}; cleanup: {cleanup_error.Message}", error);
            }
            throw;
        }
    }
}