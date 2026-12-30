using System.Collections.ObjectModel;
using System.ComponentModel;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.Json.Serialization;
using System.Windows.Media;

namespace UniversalConsoleDriverHub;

public sealed class Catalog
{
    public int Version { get; set; }
    public string Generated { get; set; } = "";
    public List<DriverPackage> Packages { get; set; } = new();
    public List<ConsoleEntry> Consoles { get; set; } = new();
}

public sealed class HardwareId
{
    public string Vid { get; set; } = "";
    public string Pid { get; set; } = "";
    public string Text => $"VID_{Vid}:PID_{Pid}";
}

public sealed class AsioInfo
{
    public string Name { get; set; } = "";
    public string Guid { get; set; } = "";
    public string X64 { get; set; } = "";
    public string X86 { get; set; } = "";
    public string X86Name { get; set; } = "";
    public string X86Guid { get; set; } = "";
}

public sealed class DriverPackage
{
    public string Key { get; set; } = "";
    public string Vendor { get; set; } = "";
    public string Family { get; set; } = "";
    public string Series { get; set; } = "";
    public string Inf { get; set; } = "";
    public string Ks { get; set; } = "";
    public string Winusb { get; set; } = "";
    public string Provider { get; set; } = "";
    public string Cp { get; set; } = "";
    public string CpArgs { get; set; } = "";
    public List<AsioInfo> Asio { get; set; } = new();
    public string Channels { get; set; } = "";
    public string Notes { get; set; } = "";
    public string Source { get; set; } = "";
    public int ConsoleCount { get; set; }

    [JsonIgnore] public string DriverDir { get; set; } = "";
    [JsonIgnore] public string PayloadDir { get; set; } = "";
    [JsonIgnore] public string ControlPanelPath { get; set; } = "";
    [JsonIgnore] public bool ControlPanelExists => !string.IsNullOrEmpty(ControlPanelPath) && File.Exists(ControlPanelPath);
    [JsonIgnore] public string AsioNames => Asio.Count == 0 ? "—" : string.Join(", ", Asio.Select(a => a.Name));
    [JsonIgnore] public string InfList => string.Join("  ·  ", new[] { Inf, Ks, Winusb }.Where(s => !string.IsNullOrWhiteSpace(s)));
}

public enum EntryState
{
    Unknown,
    Active,
    NeedsDriver,
    Ready,
    Missing,
    ClassDriver
}

public sealed class ConsoleEntry : INotifyPropertyChanged
{
    public string Id { get; set; } = "";
    public string Vendor { get; set; } = "";
    public string Series { get; set; } = "";
    public string Model { get; set; } = "";
    public string Package { get; set; } = "";
    public List<HardwareId> Ids { get; set; } = new();
    public string Vid { get; set; } = "";
    public string Pid { get; set; } = "";
    public string Channels { get; set; } = "";
    public string Notes { get; set; } = "";

    [JsonIgnore] public DriverPackage Pkg { get; set; } = new();
    [JsonIgnore] public bool IsConnected { get; set; }
    [JsonIgnore] public bool IsInstalled { get; set; }
    [JsonIgnore] public bool IsStaged { get; set; }
    [JsonIgnore] public bool AsioReady { get; set; }
    [JsonIgnore] public string BoundDriver { get; set; } = "";
    [JsonIgnore] public string ConnectedDevice { get; set; } = "";
    [JsonIgnore] public string Status { get; set; } = "Not installed";
    [JsonIgnore] public EntryState State { get; set; } = EntryState.Unknown;
    [JsonIgnore] public bool Busy { get; set; }

    public event PropertyChangedEventHandler? PropertyChanged;

    [JsonIgnore] public string UsbIdText
    {
        get
        {
            if (Ids.Count == 0) return $"VID_{Vid}:PID_{Pid}";
            var first = Ids[0];
            return Ids.Count == 1 ? first.Text : $"{first.Text}  +{Ids.Count - 1}";
        }
    }

    [JsonIgnore] public string AllIdsText => Ids.Count == 0 ? UsbIdText : string.Join("\n", Ids.Select(i => i.Text));

    [JsonIgnore] public string StatusColor => State switch
    {
        EntryState.Active => "#38E1B0",
        EntryState.NeedsDriver => "#F0B35B",
        EntryState.ClassDriver => "#F0B35B",
        EntryState.Ready => "#68A8FF",
        EntryState.Missing => "#6E7A90",
        _ => "#6E7A90"
    };

    [JsonIgnore] public Brush StatusBrush => BrushCache.Get(StatusColor);

    [JsonIgnore] public Brush VendorBrush => BrushCache.Vendor(Vendor);

    [JsonIgnore] public string ActionLabel => IsInstalled ? "Repair" : (IsConnected ? "Install" : "Stage");

    [JsonIgnore] public bool ShowChannels => !string.IsNullOrWhiteSpace(Channels);

    [JsonIgnore] public string ChannelText => string.IsNullOrWhiteSpace(Channels) ? "" : Channels;

    [JsonIgnore] public string DriverLine
    {
        get
        {
            if (!IsConnected) return IsStaged ? "Package staged — connect the console" : "No console detected";
            if (IsInstalled) return $"Vendor driver · {BoundDriver}";
            return string.IsNullOrEmpty(BoundDriver) ? "No audio driver bound" : $"Bound to {BoundDriver}";
        }
    }

    [JsonIgnore] public string AsioLine => AsioReady ? "ASIO registered" : "ASIO not registered";

    [JsonIgnore] public string ConnectionText => IsConnected
        ? (string.IsNullOrWhiteSpace(ConnectedDevice) ? "USB device detected" : ConnectedDevice)
        : (IsStaged ? "Not connected — driver staged" : "Not connected");

    public void RefreshAll()
    {
        OnPropertyChanged(nameof(IsConnected));
        OnPropertyChanged(nameof(IsInstalled));
        OnPropertyChanged(nameof(IsStaged));
        OnPropertyChanged(nameof(AsioReady));
        OnPropertyChanged(nameof(Status));
        OnPropertyChanged(nameof(State));
        OnPropertyChanged(nameof(StatusColor));
        OnPropertyChanged(nameof(StatusBrush));
        OnPropertyChanged(nameof(ActionLabel));
        OnPropertyChanged(nameof(DriverLine));
        OnPropertyChanged(nameof(AsioLine));
        OnPropertyChanged(nameof(ConnectionText));
        OnPropertyChanged(nameof(Busy));
    }

    private void OnPropertyChanged(string name) => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
}

public sealed class VendorItem
{
    public string Name { get; set; } = "";
    public int Count { get; set; }
    public Brush Brush { get; set; } = Brushes.Gray;
}

public static class BrushCache
{
    private static readonly Dictionary<string, Brush> Cache = new(StringComparer.OrdinalIgnoreCase);

    public static Brush Get(string hex)
    {
        lock (Cache)
        {
            if (Cache.TryGetValue(hex, out var b)) return b;
            var brush = (Brush)new BrushConverter().ConvertFromString(hex)!;
            brush.Freeze();
            Cache[hex] = brush;
            return brush;
        }
    }

    public static Brush Vendor(string vendor) => Get(vendor.ToLowerInvariant() switch
    {
        "behringer" => "#FF6B4A",
        "klark teknik" => "#3ED6C4",
        "allen & heath" => "#4C8DFF",
        "soundcraft" => "#7BD66B",
        "presonus" => "#B98CFF",
        "fender" => "#FF4D6D",
        _ => "#8A94A6"
    });
}

public sealed record PnpDevice(
    string InstanceId,
    string Description,
    string ClassName,
    string Manufacturer,
    string Status,
    string DriverName);

public sealed record InstalledDriver(
    string PublishedName,
    string OriginalName,
    string Provider,
    string ClassName,
    string Version);

public sealed class ScanResult
{
    public List<PnpDevice> Devices { get; } = new();
    public List<InstalledDriver> Drivers { get; } = new();
    public Dictionary<string, string> OriginalByPublished { get; } = new(StringComparer.OrdinalIgnoreCase);
}
