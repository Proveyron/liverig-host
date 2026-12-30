using System.Diagnostics;
using System.IO;
using Microsoft.Win32;

namespace UniversalConsoleDriverHub;

public sealed record InstallOutcome(bool MainInstalled, int Staged, int Asio, string Message);

public static class DriverService
{
    public static string DriverDir(DriverPackage pkg)
    {
        if (Directory.Exists(pkg.PayloadDir)) return pkg.PayloadDir;
        if (Directory.Exists(pkg.Source)) return pkg.Source;
        return pkg.PayloadDir;
    }

    public static string ResolveInf(DriverPackage pkg, string infName)
    {
        if (string.IsNullOrWhiteSpace(infName)) return "";
        var dir = DriverDir(pkg);
        var candidate = Path.Combine(dir, infName);
        if (File.Exists(candidate)) return candidate;
        candidate = Path.Combine(pkg.Source, infName);
        return File.Exists(candidate) ? candidate : "";
    }

    public static async Task<InstallOutcome> InstallAsync(
        DriverPackage pkg,
        bool connected,
        Action<string> log,
        CancellationToken token = default)
    {
        var staged = 0;
        var mainInstalled = false;

        var infs = new[] { pkg.Inf, pkg.Ks, pkg.Winusb }
            .Where(s => !string.IsNullOrWhiteSpace(s))
            .Select(s => ResolveInf(pkg, s))
            .Where(s => !string.IsNullOrWhiteSpace(s))
            .Distinct(StringComparer.OrdinalIgnoreCase)
            .ToList();

        if (infs.Count == 0)
        {
            var msg = $"{pkg.Family}: no driver package found";
            log(msg);
            return new InstallOutcome(false, 0, 0, msg);
        }

        foreach (var inf in infs)
        {
            token.ThrowIfCancellationRequested();
            log($"Staging {Path.GetFileName(inf)}…");
            var (code, output) = await Task.Run(() => Pnp.Run("pnputil.exe", $"/add-driver \"{inf}\""), token);
            if (code == 0) staged++;
            foreach (var line in OutputLines(output).Take(3))
                log("  " + line);
        }

        if (connected)
        {
            var main = ResolveInf(pkg, pkg.Inf);
            if (!string.IsNullOrWhiteSpace(main))
            {
                token.ThrowIfCancellationRequested();
                log($"Binding {pkg.Family} to the connected console…");
                var (code, output) = await Task.Run(() => Pnp.Run("pnputil.exe", $"/add-driver \"{main}\" /install"), token);
                mainInstalled = code == 0;
                foreach (var line in OutputLines(output).Take(4))
                    log("  " + line);

                // The KS / WinUSB companion only exists after the main function driver enumerates.
                foreach (var inf in infs.Where(i => !i.Equals(main, StringComparison.OrdinalIgnoreCase)))
                {
                    var (c, o) = await Task.Run(() => Pnp.Run("pnputil.exe", $"/add-driver \"{inf}\" /install"), token);
                    if (c != 0)
                        foreach (var line in OutputLines(o).Take(2))
                            log("  " + line);
                }
            }
        }

        token.ThrowIfCancellationRequested();
        var asio = RegisterAsio(pkg, log);
        var message = mainInstalled
            ? $"{pkg.Family}: driver bound"
            : connected
                ? $"{pkg.Family}: staged (binding may need a reconnect)"
                : $"{pkg.Family}: staged";
        log(message);
        return new InstallOutcome(mainInstalled, staged, asio, message);
    }

    public static int RegisterAsio(DriverPackage pkg, Action<string> log)
    {
        var dir = AsioDirectory(pkg);
        if (string.IsNullOrWhiteSpace(dir))
        {
            log($"{pkg.Family}: no ASIO DLL folder");
            return 0;
        }

        var count = 0;
        foreach (var asio in pkg.Asio)
        {
            var x64 = Path.Combine(dir, asio.X64);
            var x86 = string.IsNullOrWhiteSpace(asio.X86) ? "" : Path.Combine(dir, asio.X86);

            if (File.Exists(x64))
            {
                try
                {
                    WriteAsio(asio.Name, asio.Guid, x64, RegistryView.Registry64);
                    log($"ASIO registered: {asio.Name}");
                    count++;
                }
                catch (Exception ex)
                {
                    log($"ASIO {asio.Name}: {ex.Message}");
                }
            }
            else
            {
                log($"ASIO missing: {x64}");
            }

            if (File.Exists(x86))
            {
                try
                {
                    var name = string.IsNullOrWhiteSpace(asio.X86Name) ? asio.Name : asio.X86Name;
                    var guid = string.IsNullOrWhiteSpace(asio.X86Guid) ? asio.Guid : asio.X86Guid;
                    WriteAsio(name, guid, x86, RegistryView.Registry32);
                    log($"ASIO (32-bit) registered: {name}");
                    count++;
                }
                catch (Exception ex)
                {
                    log($"ASIO 32-bit {asio.Name}: {ex.Message}");
                }
            }
        }
        return count;
    }

    private static string AsioDirectory(DriverPackage pkg)
    {
        foreach (var dir in new[] { pkg.Source, DriverDir(pkg) })
        {
            if (string.IsNullOrWhiteSpace(dir) || !Directory.Exists(dir)) continue;
            if (pkg.Asio.Any(a => File.Exists(Path.Combine(dir, a.X64)))) return dir;
        }
        return "";
    }

    private static void WriteAsio(string name, string guid, string dll, RegistryView view)
    {
        using var hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, view);
        using (var asio = hklm.CreateSubKey($@"SOFTWARE\ASIO\{name}"))
        {
            asio.SetValue("CLSID", guid, RegistryValueKind.String);
            asio.SetValue("Description", name, RegistryValueKind.String);
            asio.SetValue("Message", "", RegistryValueKind.String);
        }
        using (var clsid = hklm.CreateSubKey($@"SOFTWARE\Classes\CLSID\{guid}\InprocServer32"))
        {
            clsid.SetValue(null, dll, RegistryValueKind.String);
            clsid.SetValue("ThreadingModel", "Apartment", RegistryValueKind.String);
        }
    }

    public static bool IsAsioRegistered(DriverPackage pkg)
    {
        if (pkg.Asio.Count == 0) return false;
        try
        {
            using var hklm = RegistryKey.OpenBaseKey(RegistryHive.LocalMachine, RegistryView.Registry64);
            foreach (var asio in pkg.Asio)
            {
                using var key = hklm.OpenSubKey($@"SOFTWARE\ASIO\{asio.Name}");
                if (key is null) continue;
                var clsid = key.GetValue("CLSID") as string;
                if (string.Equals(clsid, asio.Guid, StringComparison.OrdinalIgnoreCase)) return true;
            }
        }
        catch
        {
            // reported as not registered
        }
        return false;
    }

    public static bool LaunchControlPanel(DriverPackage pkg, out string error)
    {
        error = "";
        if (!pkg.ControlPanelExists)
        {
            error = "Control panel not installed. Use the vendor package for the full app.";
            return false;
        }
        try
        {
            var psi = new ProcessStartInfo(pkg.ControlPanelPath)
            {
                UseShellExecute = true,
                WorkingDirectory = Path.GetDirectoryName(pkg.ControlPanelPath) ?? ""
            };
            if (!string.IsNullOrWhiteSpace(pkg.CpArgs)) psi.Arguments = pkg.CpArgs;
            Process.Start(psi);
            return true;
        }
        catch (Exception ex)
        {
            error = ex.Message;
            return false;
        }
    }

    public static void OpenFolder(string path)
    {
        if (!Directory.Exists(path)) return;
        Process.Start(new ProcessStartInfo("explorer.exe", $"\"{path}\"") { UseShellExecute = true });
    }

    private static IEnumerable<string> OutputLines(string text)
        => text.Split('\n')
            .Select(l => l.Trim())
            .Where(l => l.Length > 0 && !l.StartsWith("Microsoft PnP Utility", StringComparison.OrdinalIgnoreCase));
}
