using System.IO;
using System.IO.Compression;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;

namespace UniversalConsoleDriverHub;

public static class PayloadBootstrapper
{
    public static string DataRoot { get; private set; } = "";
    public static string PayloadRoot { get; private set; } = "";
    public static string LogPath { get; private set; } = "";

    public static void Initialise()
    {
        DataRoot = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.CommonApplicationData),
            "Universal Console Driver");
        try
        {
            Directory.CreateDirectory(DataRoot);
        }
        catch
        {
            DataRoot = Path.Combine(
                Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
                "Universal Console Driver");
            Directory.CreateDirectory(DataRoot);
        }
        LogPath = Path.Combine(DataRoot, "driver-hub.log");

        var version = Assembly.GetExecutingAssembly().GetName().Version?.ToString() ?? "1.0.0.0";
        var stamp = Path.Combine(DataRoot, "payload.version");
        var extractDir = Path.Combine(DataRoot, "payload");

        var embedded = Assembly.GetExecutingAssembly()
            .GetManifestResourceNames()
            .FirstOrDefault(n => n.Equals("payload.zip", StringComparison.OrdinalIgnoreCase));

        if (embedded is not null)
        {
            using var stream = Assembly.GetExecutingAssembly().GetManifestResourceStream(embedded)!;
            var hash = Convert.ToHexString(SHA256.HashData(stream))[..16];
            stream.Position = 0;
            var stampValue = $"{version}-{hash}";
            var current = File.Exists(stamp) ? File.ReadAllText(stamp).Trim() : "";
            if (current != stampValue || !Directory.Exists(extractDir))
            {
                try
                {
                    var temp = extractDir + ".new";
                    if (Directory.Exists(temp)) Directory.Delete(temp, true);
                    Directory.CreateDirectory(temp);
                    ZipFile.ExtractToDirectory(stream, temp, true);
                    if (Directory.Exists(extractDir)) Directory.Delete(extractDir, true);
                    Directory.Move(temp, extractDir);
                    File.WriteAllText(stamp, stampValue);
                }
                catch (Exception ex)
                {
                    Log.Write("Payload extraction failed: " + ex.Message);
                }
            }
            PayloadRoot = extractDir;
        }
        else
        {
            // development / folder distribution: packages sit next to the exe
            var external = Path.Combine(AppContext.BaseDirectory, "packages");
            PayloadRoot = Directory.Exists(external) ? external : AppContext.BaseDirectory;
        }

        Log.Write($"Payload: {PayloadRoot}");
    }
}

public static class CatalogLoader
{
    public static Catalog Load()
    {
        var json = ReadCatalogJson();
        var catalog = JsonSerializer.Deserialize<Catalog>(json, new JsonSerializerOptions
        {
            PropertyNameCaseInsensitive = true
        }) ?? new Catalog();

        var byKey = catalog.Packages.ToDictionary(p => p.Key, StringComparer.OrdinalIgnoreCase);
        foreach (var pkg in catalog.Packages)
        {
            pkg.PayloadDir = Path.Combine(PayloadBootstrapper.PayloadRoot, pkg.Key, "driver");
            pkg.DriverDir = Directory.Exists(pkg.PayloadDir) ? pkg.PayloadDir : pkg.Source;
            pkg.ControlPanelPath = ResolveControlPanel(pkg);
        }

        foreach (var entry in catalog.Consoles)
        {
            if (byKey.TryGetValue(entry.Package, out var pkg))
                entry.Pkg = pkg;
        }

        return catalog;
    }

    private static string ReadCatalogJson()
    {
        var external = Path.Combine(AppContext.BaseDirectory, "catalog.json");
        if (File.Exists(external)) return File.ReadAllText(external);

        var asm = Assembly.GetExecutingAssembly();
        var name = asm.GetManifestResourceNames()
            .FirstOrDefault(n => n.Equals("catalog.json", StringComparison.OrdinalIgnoreCase));
        if (name is null) throw new FileNotFoundException("catalog.json not found");
        using var stream = asm.GetManifestResourceStream(name)!;
        using var reader = new StreamReader(stream);
        return reader.ReadToEnd();
    }

    private static string ResolveControlPanel(DriverPackage pkg)
    {
        if (string.IsNullOrWhiteSpace(pkg.Cp)) return "";

        if (Path.IsPathRooted(pkg.Cp))
            return File.Exists(pkg.Cp) ? pkg.Cp : "";

        var candidates = new[]
        {
            Path.Combine(pkg.Source, pkg.Cp),
            Path.Combine(pkg.DriverDir, pkg.Cp),
            Path.GetFullPath(Path.Combine(pkg.DriverDir, "..", pkg.Cp)),
            Path.GetFullPath(Path.Combine(pkg.DriverDir, "..", "..", pkg.Cp)),
            Path.GetFullPath(Path.Combine(pkg.DriverDir, "..", "..", "..", pkg.Cp))
        };
        return candidates.FirstOrDefault(File.Exists) ?? "";
    }
}

public static class Log
{
    private static readonly object Gate = new();

    public static void Write(string message)
    {
        try
        {
            var line = $"{DateTime.Now:HH:mm:ss}  {message}{Environment.NewLine}";
            lock (Gate)
                File.AppendAllText(PayloadBootstrapper.LogPath, line);
        }
        catch
        {
            // never let logging break the installer
        }
    }
}
