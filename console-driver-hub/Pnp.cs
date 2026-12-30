using System.Diagnostics;
using System.Security.Principal;
using System.Text;

namespace UniversalConsoleDriverHub;

public static class Pnp
{
    public static bool IsAdministrator
    {
        get
        {
            try
            {
                using var identity = WindowsIdentity.GetCurrent();
                return new WindowsPrincipal(identity).IsInRole(WindowsBuiltInRole.Administrator);
            }
            catch
            {
                return false;
            }
        }
    }

    public static ScanResult Scan()
    {
        var result = new ScanResult();

        var devices = Run("pnputil.exe", "/enum-devices /connected").Output;
        foreach (var block in Blocks(devices))
        {
            var f = Fields(block);
            if (!f.TryGetValue("instanceid", out var id) || string.IsNullOrWhiteSpace(id)) continue;
            result.Devices.Add(new PnpDevice(
                id.Trim(),
                Get(f, "devicedescription"),
                Get(f, "classname"),
                Get(f, "manufacturername"),
                Get(f, "status"),
                Get(f, "drivername")));
        }

        var drivers = Run("pnputil.exe", "/enum-drivers").Output;
        foreach (var block in Blocks(drivers))
        {
            var f = Fields(block);
            var published = Get(f, "publishedname");
            var original = Get(f, "originalname");
            if (string.IsNullOrWhiteSpace(published) || string.IsNullOrWhiteSpace(original)) continue;
            result.Drivers.Add(new InstalledDriver(
                published.Trim(),
                original.Trim(),
                Get(f, "providername"),
                Get(f, "classname"),
                Get(f, "driverversion")));
            result.OriginalByPublished[published.Trim()] = original.Trim();
        }

        return result;
    }

    public static string OriginalInf(ScanResult scan, string published)
    {
        if (string.IsNullOrWhiteSpace(published)) return "";
        return scan.OriginalByPublished.TryGetValue(published.Trim(), out var original) ? original : published.Trim();
    }

    public static (int ExitCode, string Output) Run(string exe, string arguments, int timeoutMs = 120_000)
    {
        try
        {
            var psi = new ProcessStartInfo(exe, arguments)
            {
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true,
                StandardOutputEncoding = Encoding.UTF8,
                StandardErrorEncoding = Encoding.UTF8
            };
            using var process = Process.Start(psi);
            if (process is null) return (-1, "Could not start " + exe);

            var output = process.StandardOutput.ReadToEnd();
            var error = process.StandardError.ReadToEnd();
            if (!process.WaitForExit(timeoutMs))
            {
                try { process.Kill(true); } catch { }
                return (-1, output + error + "\nTimed out.");
            }
            if (!string.IsNullOrWhiteSpace(error)) output += "\n" + error;
            return (process.ExitCode, output.Trim());
        }
        catch (Exception ex)
        {
            return (-1, ex.Message);
        }
    }

    private static IEnumerable<string> Blocks(string text)
    {
        var sb = new StringBuilder();
        foreach (var raw in text.Split('\n'))
        {
            var line = raw.TrimEnd('\r');
            if (string.IsNullOrWhiteSpace(line))
            {
                if (sb.Length > 0)
                {
                    yield return sb.ToString();
                    sb.Clear();
                }
                continue;
            }
            if (line.StartsWith("Microsoft PnP Utility", StringComparison.OrdinalIgnoreCase))
                continue;
            sb.AppendLine(line);
        }
        if (sb.Length > 0) yield return sb.ToString();
    }

    private static Dictionary<string, string> Fields(string block)
    {
        var map = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var raw in block.Split('\n'))
        {
            var line = raw.Trim();
            var colon = line.IndexOf(':');
            if (colon <= 0) continue;
            var key = line[..colon].Replace(" ", "").Trim();
            var value = line[(colon + 1)..].Trim();
            map[key] = value;
        }
        return map;
    }

    private static string Get(Dictionary<string, string> fields, string key)
        => fields.TryGetValue(key, out var v) ? v : "";
}
