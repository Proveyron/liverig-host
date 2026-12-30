using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace UniversalConsoleDriverHub;

public partial class MainWindow : Window, INotifyPropertyChanged
{
    private readonly Catalog _catalog;
    private bool _suppressVendorFilter;

    public MainWindow()
    {
        _catalog = CatalogLoader.Load();

        Entries = new ObservableCollection<ConsoleEntry>();
        Vendors = new ObservableCollection<VendorItem>();
        foreach (var console in _catalog.Consoles)
            Entries.Add(console);

        View = CollectionViewSource.GetDefaultView(Entries);
        View.GroupDescriptions.Add(new PropertyGroupDescription(nameof(ConsoleEntry.Vendor)));
        View.SortDescriptions.Add(new SortDescription(nameof(ConsoleEntry.Vendor), ListSortDirection.Ascending));
        View.SortDescriptions.Add(new SortDescription(nameof(ConsoleEntry.Series), ListSortDirection.Ascending));
        View.SortDescriptions.Add(new SortDescription(nameof(ConsoleEntry.Model), ListSortDirection.Ascending));
        View.Filter = FilterEntry;

        RefreshCommand = new RelayCommand(async _ => await RefreshAsync(), _ => !IsBusy);
        InstallAllCommand = new RelayCommand(async _ => await InstallAllAsync(), _ => !IsBusy);
        InstallEntryCommand = new RelayCommand(async p => await InstallEntryAsync(p as ConsoleEntry),
            p => p is ConsoleEntry && !IsBusy);
        ControlPanelCommand = new RelayCommand(OpenControlPanel, p => p is ConsoleEntry && !IsBusy);
        OpenFolderCommand = new RelayCommand(OpenFolder, p => p is ConsoleEntry);
        OpenLogCommand = new RelayCommand(_ => OpenLog());
        CopyIdsCommand = new RelayCommand(p =>
        {
            if (p is ConsoleEntry e) Clipboard.SetText(e.AllIdsText);
        }, p => p is ConsoleEntry);

        InitializeComponent();
        DataContext = this;

        UpdateAdmin();
        UpdateListLabels();
        Loaded += OnLoaded;
    }

    public ObservableCollection<ConsoleEntry> Entries { get; }
    public ObservableCollection<VendorItem> Vendors { get; }
    public ICollectionView View { get; }

    public ICommand RefreshCommand { get; }
    public ICommand InstallAllCommand { get; }
    public ICommand InstallEntryCommand { get; }
    public ICommand ControlPanelCommand { get; }
    public ICommand OpenFolderCommand { get; }
    public ICommand OpenLogCommand { get; }
    public ICommand CopyIdsCommand { get; }

    private ConsoleEntry? _selectedEntry;
    public ConsoleEntry? SelectedEntry
    {
        get => _selectedEntry;
        set
        {
            if (ReferenceEquals(_selectedEntry, value)) return;
            _selectedEntry = value;
            OnPropertyChanged();
            if (value is not null && ConsoleList is not null)
                ConsoleList.ScrollIntoView(value);
            CommandManager.InvalidateRequerySuggested();
        }
    }

    private VendorItem? _selectedVendor;
    public VendorItem? SelectedVendor
    {
        get => _selectedVendor;
        set
        {
            if (ReferenceEquals(_selectedVendor, value)) return;
            _selectedVendor = value;
            OnPropertyChanged();
            if (!_suppressVendorFilter)
            {
                View.Refresh();
                UpdateListLabels();
            }
        }
    }

    private string _searchText = "";
    public string SearchText
    {
        get => _searchText;
        set
        {
            if (_searchText == value) return;
            _searchText = value;
            OnPropertyChanged();
            View.Refresh();
            UpdateListLabels();
        }
    }

    private string _filterMode = "All";
    public string FilterMode
    {
        get => _filterMode;
        set
        {
            if (_filterMode == value) return;
            _filterMode = value;
            OnPropertyChanged();
            View.Refresh();
            UpdateListLabels();
        }
    }

    private bool _isBusy;
    public bool IsBusy
    {
        get => _isBusy;
        set
        {
            if (_isBusy == value) return;
            _isBusy = value;
            OnPropertyChanged();
            CommandManager.InvalidateRequerySuggested();
        }
    }

    private string _statusLine = "Ready.";
    public string StatusLine
    {
        get => _statusLine;
        set { if (_statusLine == value) return; _statusLine = value; OnPropertyChanged(); }
    }

    private double _progress;
    public double Progress
    {
        get => _progress;
        set { if (Math.Abs(_progress - value) < 0.01) return; _progress = value; OnPropertyChanged(); }
    }

    private string _listTitle = "";
    public string ListTitle
    {
        get => _listTitle;
        set { if (_listTitle == value) return; _listTitle = value; OnPropertyChanged(); }
    }

    private string _listSubtitle = "";
    public string ListSubtitle
    {
        get => _listSubtitle;
        set { if (_listSubtitle == value) return; _listSubtitle = value; OnPropertyChanged(); }
    }

    private int _supportedCount;
    public int SupportedCount
    {
        get => _supportedCount;
        set { if (_supportedCount == value) return; _supportedCount = value; OnPropertyChanged(); }
    }

    private int _packageCount;
    public int PackageCount
    {
        get => _packageCount;
        set { if (_packageCount == value) return; _packageCount = value; OnPropertyChanged(); }
    }

    private int _connectedCount;
    public int ConnectedCount
    {
        get => _connectedCount;
        set { if (_connectedCount == value) return; _connectedCount = value; OnPropertyChanged(); }
    }

    private int _readyCount;
    public int ReadyCount
    {
        get => _readyCount;
        set { if (_readyCount == value) return; _readyCount = value; OnPropertyChanged(); }
    }

    private string _adminText = "";
    public string AdminText
    {
        get => _adminText;
        set { if (_adminText == value) return; _adminText = value; OnPropertyChanged(); }
    }

    private Brush _adminBrush = Brushes.Gray;
    public Brush AdminBrush
    {
        get => _adminBrush;
        set { if (ReferenceEquals(_adminBrush, value)) return; _adminBrush = value; OnPropertyChanged(); }
    }

    private async void OnLoaded(object sender, RoutedEventArgs e)
    {
        await RefreshAsync();
        if (!string.IsNullOrWhiteSpace(App.ScreenshotPath))
        {
            SelectedEntry = Entries.FirstOrDefault(x => x.IsConnected)
                            ?? Entries.FirstOrDefault();
            await CaptureScreenshotAsync(App.ScreenshotPath!);
        }
    }

    public async Task RefreshAsync(bool silent = false)
    {
        if (IsBusy) return;
        IsBusy = true;
        Progress = 0;
        if (!silent) StatusLine = "Scanning PnP devices and the driver store…";

        try
        {
            var scan = await Task.Run(Pnp.Scan);
            var asioCache = new Dictionary<string, bool>(StringComparer.OrdinalIgnoreCase);

            foreach (var entry in Entries)
            {
                var pkg = entry.Pkg;
                if (string.IsNullOrWhiteSpace(pkg.Key)) continue;

                var ids = entry.Ids.Count > 0
                    ? entry.Ids
                    : new List<HardwareId> { new() { Vid = entry.Vid, Pid = entry.Pid } };

                var matches = scan.Devices
                    .Where(d => ids.Any(id => d.InstanceId.StartsWith(
                        $"USB\\VID_{id.Vid}&PID_{id.Pid}", StringComparison.OrdinalIgnoreCase)))
                    .ToList();

                bool IsOurs(PnpDevice d) => IsOurDriver(scan, d.DriverName, pkg);
                var chosen = matches.FirstOrDefault(IsOurs)
                             ?? matches.FirstOrDefault(d => d.ClassName.Equals("MEDIA", StringComparison.OrdinalIgnoreCase))
                             ?? matches.FirstOrDefault(d => !d.DriverName.Equals("usb.inf", StringComparison.OrdinalIgnoreCase))
                             ?? matches.FirstOrDefault();

                entry.IsConnected = matches.Count > 0;
                entry.BoundDriver = chosen?.DriverName ?? "";
                entry.ConnectedDevice = chosen?.Description ?? "";
                entry.IsInstalled = chosen is not null && IsOurs(chosen);
                entry.IsStaged = scan.Drivers.Any(d => d.OriginalName.Equals(pkg.Inf, StringComparison.OrdinalIgnoreCase));

                if (!asioCache.TryGetValue(pkg.Key, out var asio))
                {
                    asio = DriverService.IsAsioRegistered(pkg);
                    asioCache[pkg.Key] = asio;
                }
                entry.AsioReady = asio;

                if (entry.IsInstalled)
                {
                    entry.State = EntryState.Active;
                    entry.Status = "Active";
                }
                else if (entry.IsConnected && entry.BoundDriver.Equals("usbaudio2.inf", StringComparison.OrdinalIgnoreCase))
                {
                    entry.State = EntryState.ClassDriver;
                    entry.Status = "Class driver";
                }
                else if (entry.IsConnected)
                {
                    entry.State = EntryState.NeedsDriver;
                    entry.Status = "Needs driver";
                }
                else if (entry.IsStaged)
                {
                    entry.State = EntryState.Ready;
                    entry.Status = "Ready";
                }
                else
                {
                    entry.State = EntryState.Missing;
                    entry.Status = "Not installed";
                }

                entry.RefreshAll();
            }

            RebuildVendors();
            UpdateCounts();
            View.Refresh();
            UpdateListLabels();

            if (SelectedEntry is null)
                SelectedEntry = Entries.FirstOrDefault(x => x.IsConnected) ?? Entries.FirstOrDefault();

            StatusLine = $"{ConnectedCount} connected · {ReadyCount} of {PackageCount} packages staged · {SupportedCount} console models";
            Log.Write(StatusLine);
        }
        catch (Exception ex)
        {
            StatusLine = "Scan failed: " + ex.Message;
            Log.Write("Scan failed: " + ex);
        }
        finally
        {
            Progress = 100;
            IsBusy = false;
        }
    }

    private static bool IsOurDriver(ScanResult scan, string published, DriverPackage pkg)
    {
        if (string.IsNullOrWhiteSpace(published)) return false;
        var original = Pnp.OriginalInf(scan, published);
        return original.Equals(pkg.Inf, StringComparison.OrdinalIgnoreCase)
               || (!string.IsNullOrWhiteSpace(pkg.Ks) && original.Equals(pkg.Ks, StringComparison.OrdinalIgnoreCase))
               || (!string.IsNullOrWhiteSpace(pkg.Winusb) && original.Equals(pkg.Winusb, StringComparison.OrdinalIgnoreCase));
    }

    private void UpdateCounts()
    {
        SupportedCount = Entries.Count;
        PackageCount = _catalog.Packages.Count;
        ConnectedCount = Entries.Where(e => e.IsConnected).Select(e => e.Package).Distinct().Count();
        ReadyCount = Entries.Where(e => e.IsInstalled || e.IsStaged).Select(e => e.Package).Distinct().Count();
    }

    private void RebuildVendors()
    {
        var keep = SelectedVendor?.Name ?? "All manufacturers";
        _suppressVendorFilter = true;
        Vendors.Clear();
        Vendors.Add(new VendorItem
        {
            Name = "All manufacturers",
            Count = Entries.Count,
            Brush = BrushCache.Get("#8A94A6")
        });

        foreach (var group in Entries.GroupBy(e => e.Vendor).OrderBy(g => g.Key))
        {
            Vendors.Add(new VendorItem
            {
                Name = group.Key,
                Count = group.Count(),
                Brush = BrushCache.Vendor(group.Key)
            });
        }
        _suppressVendorFilter = false;

        var selected = Vendors.FirstOrDefault(v => v.Name == keep) ?? Vendors[0];
        _selectedVendor = selected;
        OnPropertyChanged(nameof(SelectedVendor));
    }

    private bool FilterEntry(object item)
    {
        if (item is not ConsoleEntry entry) return false;

        var vendor = SelectedVendor?.Name ?? "All manufacturers";
        if (vendor != "All manufacturers" && !entry.Vendor.Equals(vendor, StringComparison.OrdinalIgnoreCase))
            return false;

        switch (FilterMode)
        {
            case "Connected" when !entry.IsConnected:
            case "Installed" when !(entry.IsInstalled || entry.IsStaged):
            case "NeedsDriver" when !(entry.IsConnected && !entry.IsInstalled):
                return false;
        }

        if (!string.IsNullOrWhiteSpace(SearchText))
        {
            var q = SearchText.Trim();
            var hay = string.Join(" ",
                entry.Model, entry.Vendor, entry.Series, entry.Package,
                string.Join(" ", entry.Ids.Select(i => i.Text)), entry.Notes);
            if (!hay.Contains(q, StringComparison.OrdinalIgnoreCase)) return false;
        }
        return true;
    }

    private void UpdateListLabels()
    {
        var count = Entries.Count(e => FilterEntry(e));
        ListTitle = $"{count} console model{(count == 1 ? "" : "s")} shown";
        var mode = FilterMode switch
        {
            "Connected" => "Connected now",
            "Installed" => "Driver ready",
            "NeedsDriver" => "Needs driver",
            _ => "All consoles"
        };
        ListSubtitle = $"{mode}  ·  {SelectedVendor?.Name ?? "All manufacturers"}";
    }

    private void Filter_Checked(object sender, RoutedEventArgs e)
    {
        if (sender is RadioButton { Tag: string tag } && tag != FilterMode)
            FilterMode = tag;
    }

    private async Task InstallEntryAsync(ConsoleEntry? entry)
    {
        if (entry is null || IsBusy) return;
        IsBusy = true;
        Progress = 10;
        StatusLine = $"Installing {entry.Model}…";
        try
        {
            var connected = entry.IsConnected;
            var result = await DriverService.InstallAsync(entry.Pkg, connected, LogToUi);
            StatusLine = result.Message;
            SelectedEntry = entry;
        }
        catch (Exception ex)
        {
            StatusLine = "Install failed: " + ex.Message;
            Log.Write("Install failed: " + ex);
        }
        finally
        {
            Progress = 100;
            IsBusy = false;
        }
        await RefreshAsync(silent: true);
    }

    private async Task InstallAllAsync()
    {
        if (IsBusy) return;
        IsBusy = true;
        Progress = 0;
        try
        {
            var packages = _catalog.Packages;
            for (var i = 0; i < packages.Count; i++)
            {
                var pkg = packages[i];
                var connected = Entries.Any(e => e.Package.Equals(pkg.Key, StringComparison.OrdinalIgnoreCase) && e.IsConnected);
                StatusLine = $"Installing {pkg.Family} ({i + 1}/{packages.Count})…";
                Progress = (i / (double)packages.Count) * 100;
                await DriverService.InstallAsync(pkg, connected, LogToUi);
                Progress = ((i + 1) / (double)packages.Count) * 100;
            }
            StatusLine = "All packages staged. Connect a console to bind its driver.";
        }
        catch (Exception ex)
        {
            StatusLine = "Install all failed: " + ex.Message;
            Log.Write("Install all failed: " + ex);
        }
        finally
        {
            Progress = 100;
            IsBusy = false;
        }
        await RefreshAsync(silent: true);
        StatusLine = $"{ReadyCount} of {PackageCount} packages ready · {ConnectedCount} console(s) connected";
    }

    private void LogToUi(string message)
    {
        Log.Write(message);
        StatusLine = message;
    }

    private void OpenControlPanel(object? parameter)
    {
        if (parameter is not ConsoleEntry entry) return;
        if (!DriverService.LaunchControlPanel(entry.Pkg, out var error))
            MessageBox.Show(error, "Control panel", MessageBoxButton.OK, MessageBoxImage.Information);
    }

    private void OpenFolder(object? parameter)
    {
        if (parameter is ConsoleEntry entry)
            DriverService.OpenFolder(DriverService.DriverDir(entry.Pkg));
    }

    private void OpenLog()
    {
        try
        {
            if (File.Exists(PayloadBootstrapper.LogPath))
                Process.Start(new ProcessStartInfo("notepad.exe", $"\"{PayloadBootstrapper.LogPath}\"") { UseShellExecute = true });
        }
        catch
        {
            // ignore
        }
    }

    private void UpdateAdmin()
    {
        if (Pnp.IsAdministrator)
        {
            AdminText = "Administrator";
            AdminBrush = BrushCache.Get("#38E1B0");
        }
        else
        {
            AdminText = "Elevation required";
            AdminBrush = BrushCache.Get("#F0B35B");
        }
    }

    private async Task CaptureScreenshotAsync(string path)
    {
        await Dispatcher.InvokeAsync(() => { }, DispatcherPriority.ApplicationIdle);
        await Task.Delay(350);

        var dpi = VisualTreeHelper.GetDpi(this);
        var width = Math.Max(1, (int)Math.Round(ActualWidth * dpi.DpiScaleX));
        var height = Math.Max(1, (int)Math.Round(ActualHeight * dpi.DpiScaleY));
        var bitmap = new RenderTargetBitmap(width, height, dpi.PixelsPerInchX, dpi.PixelsPerInchY, PixelFormats.Pbgra32);
        bitmap.Render(this);

        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(bitmap));
        Directory.CreateDirectory(Path.GetDirectoryName(Path.GetFullPath(path))!);
        using var stream = File.Create(path);
        encoder.Save(stream);
        Log.Write("Screenshot saved: " + path);
        Application.Current.Shutdown();
    }

    protected override void OnSourceInitialized(EventArgs e)
    {
        base.OnSourceInitialized(e);
        try
        {
            var hwnd = new WindowInteropHelper(this).Handle;
            var enabled = 1;
            if (DwmSetWindowAttribute(hwnd, 20, ref enabled, sizeof(int)) != 0)
                DwmSetWindowAttribute(hwnd, 19, ref enabled, sizeof(int));
        }
        catch
        {
            // dark title bar is cosmetic only
        }
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attribute, ref int value, int size);

    public event PropertyChangedEventHandler? PropertyChanged;

    private void OnPropertyChanged([CallerMemberName] string? name = null)
        => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
}
