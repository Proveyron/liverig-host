using System.IO;
using System.Windows;
using System.Windows.Threading;

namespace UniversalConsoleDriverHub;

public partial class App : Application
{
    public static string? ScreenshotPath { get; private set; }

    protected override void OnStartup(StartupEventArgs e)
    {
        string? selfTest = null;
        for (var i = 0; i < e.Args.Length; i++)
        {
            if (e.Args[i].Equals("--screenshot", StringComparison.OrdinalIgnoreCase) && i + 1 < e.Args.Length)
                ScreenshotPath = e.Args[i + 1];
            if (e.Args[i].Equals("--selftest", StringComparison.OrdinalIgnoreCase) && i + 1 < e.Args.Length)
                selfTest = e.Args[i + 1];
        }

        DispatcherUnhandledException += OnUnhandled;
        PayloadBootstrapper.Initialise();

        if (selfTest is not null)
        {
            var ok = RunSelfTest(selfTest);
            Shutdown(ok ? 0 : 1);
            return;
        }

        base.OnStartup(e);
        new MainWindow().Show();
    }

    private static bool RunSelfTest(string path)
    {
        var lines = new List<string>();
        var failures = 0;
        try
        {
            var catalog = CatalogLoader.Load();
            lines.Add($"catalog: {catalog.Packages.Count} packages, {catalog.Consoles.Count} console models");
            lines.Add($"payload: {PayloadBootstrapper.PayloadRoot}");
            lines.Add("");

            foreach (var pkg in catalog.Packages)
            {
                var dir = DriverService.DriverDir(pkg);
                var missing = new List<string>();
                foreach (var inf in new[] { pkg.Inf, pkg.Ks, pkg.Winusb })
                {
                    if (string.IsNullOrWhiteSpace(inf)) continue;
                    if (!File.Exists(Path.Combine(dir, inf))) missing.Add(inf);
                }
                foreach (var asio in pkg.Asio)
                {
                    if (!string.IsNullOrWhiteSpace(asio.X64) && !File.Exists(Path.Combine(dir, asio.X64)))
                        missing.Add(asio.X64);
                    if (!string.IsNullOrWhiteSpace(asio.X86) && !File.Exists(Path.Combine(dir, asio.X86)))
                        missing.Add(asio.X86);
                }
                var cp = string.IsNullOrWhiteSpace(pkg.ControlPanelPath) ? "no panel" : "panel";
                lines.Add($"{pkg.Key,-28} {pkg.ConsoleCount,3} models  inf={(missing.Count == 0 ? "ok" : string.Join(",", missing))}  {cp}");
                failures += missing.Count;
            }

            var scan = Pnp.Scan();
            lines.Add("");
            lines.Add($"PnP: {scan.Devices.Count} connected devices, {scan.Drivers.Count} driver packages");
            foreach (var d in scan.Devices.Where(d => d.InstanceId.StartsWith("USB\\VID_", StringComparison.OrdinalIgnoreCase)))
                lines.Add($"  {d.InstanceId}  [{d.ClassName}]  driver={d.DriverName}");
            lines.Add("");
            lines.Add(failures == 0 ? "RESULT: OK" : $"RESULT: {failures} missing file(s)");
        }
        catch (Exception ex)
        {
            lines.Add("RESULT: FAILED " + ex);
            failures++;
        }

        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
        File.WriteAllLines(path, lines);
        return failures == 0;
    }

    private static void OnUnhandled(object sender, DispatcherUnhandledExceptionEventArgs e)
    {
        Log.Write("Unhandled: " + e.Exception);
        MessageBox.Show(e.Exception.Message, "Universal Console Driver", MessageBoxButton.OK, MessageBoxImage.Error);
        e.Handled = true;
    }
}
