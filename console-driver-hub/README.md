# Universal Console Driver Hub

One elevated Windows installer for every console USB driver on the rig. It lists every supported model, stages the correct vendor-signed package, binds it to a connected console, and registers the matching ASIO driver for LiveRig (or any ASIO host).

![Driver Hub](ui-shot.png)

## What it does

- **Lists every supported console** from the driver INFs actually installed on this machine: 16 driver packages, 79 console models, six manufacturers.
- **Detects connected consoles** through PnP (`VID`/`PID`), shows whether the vendor driver is bound, whether the package is staged, and whether ASIO is registered.
- **Install all** stages every package's main INF, KS companion and WinUSB companion in one pass. Windows then binds the right driver automatically when any of those consoles is plugged in.
- **Install / Repair** on a row stages the package and, when that console is connected, binds the driver immediately.
- **Registers ASIO** (64-bit and 32-bit) from the vendor ASIO DLLs already on disk, so the console appears in LiveRig's ASIO list.
- **Launches each vendor control panel** (WING, X-USB, DN32, SQ, Soundcraft, Universal Control) from the same window.
- **Logs everything** to `C:\ProgramData\Universal Console Driver\driver-hub.log`.

It does **not** modify, patch, re-sign or relicense any vendor driver. The driver folders are copied as-is into the installer payload and handed to `pnputil`.

## Supported packages

| Vendor | Package | Models |
|---|---|---:|
| Behringer | X-UF (legacy X32 card) | 5 |
| Behringer | X-USB (X32 card) | 5 |
| Behringer | WING USB | 3 |
| Klark Teknik | DN32-LIVE | 3 |
| Klark Teknik | DN32-USB | 3 |
| Allen & Heath | SQ | 3 |
| Soundcraft | USB Audio (Ui24R, Si Impact, Signature, LX10, MADI-USB) | 7 |
| PreSonus | AudioBox | 8 |
| PreSonus | Studio | 10 |
| PreSonus | StudioLive Series III / SE | 13 |
| PreSonus | StudioLive AR | 7 |
| PreSonus | Revelator | 4 |
| PreSonus | Studio 192 | 2 |
| PreSonus | ioStation | 1 |
| PreSonus | StudioLive Classic | 1 |
| Fender | Quantum HD / ES | 4 |

The full model list is in `catalog.json` and in the app itself.

## Use

1. Run `dist\UniversalConsoleDriverHub.exe` (it asks for administrator; driver staging requires it). Windows SmartScreen may warn that the installer itself is unsigned; the vendor driver packages it stages are signed. Choose **More info → Run anyway**.
2. Press **Install all** once. This stages every package and registers every ASIO driver.
3. Plug in a console. Its row changes to **Active** with the bound vendor driver.
4. For a console that is already connected, press **Install** on its row or on the detail panel.
5. Press **Control panel** to open that vendor's own settings app.

If a console still shows **Needs driver** after an install, unplug/replug it once (Windows re-enumerates the composite audio function). The ASIO entry is registered even when the console is not connected.

## Build

Requirements: Windows 10/11 x64, .NET 8 SDK, Python 3, PowerShell.

```powershell
python tools\build_catalog.py       # reads the INFs on this machine -> catalog.json
powershell -File tools\build_payload.ps1
dotnet publish -c Release -r win-x64 --self-contained true `
  -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
  -p:EnableCompressionInSingleFile=true
```

The single-file installer lands in `bin\Release\net8.0-windows\win-x64\publish\UniversalConsoleDriverHub.exe` (about 82 MB, includes the .NET runtime and the driver payload).

`tools\build_catalog.py` has the package list at the top. Add a new family there if a vendor driver is installed in a different folder, then rebuild the catalog and payload.

## Payload layout

The build copies each installed vendor folder into `payload\<package-key>\driver` and embeds `payload.zip` in the exe. At first run it extracts to:

```
C:\ProgramData\Universal Console Driver\payload\<package-key>\driver
```

That is also where **Driver folder** opens. If the payload changes, the extracted copy is refreshed automatically (hash-stamped).

## Notes and limits

- The driver packages are the vendors' signed Thesycon TUSBAudio builds. They are **not** one kernel binary: each vendor has its own signed `.sys`, catalog and license. This installer is the single front end for all of them, not a merged/re-signed driver.
- The hub registers ASIO itself. On a clean PC where the vendor's own app was never installed, the vendor control panel may be missing; the ASIO driver itself is still registered and usable. Install the vendor's app if you want its full panel/extra utilities.
- `X-UF` is the old X32 card (`USB\VID_1397&PID_0006`). It is included, with both `behringer_xuf_usb.inf` and the `behringer_xuf_usb_avs.inf` audio companion, plus the X-UF control panel. It is not a UAC2 class device: it uses Behringer's vendor protocol, so it relies on that signed driver package rather than the generic UAC2 path.
- Microsoft blocks loading unsigned kernel drivers. Do not edit the bundled INF/CAT/SYS files; stage them as shipped.
- Redistributing the bundled vendor drivers is subject to each vendor's licence. This folder is built from this machine's licensed installations for this rig.
- The app needs `pnputil.exe`, present on Windows 10/11.

## Files

| Path | Purpose |
|---|---|
| `catalog.json` | Package + console catalogue generated from the installed INFs |
| `payload.zip` | Embedded vendor driver folders (INF/CAT/SYS/ASIO/control panel) |
| `MainWindow.xaml` | The UI |
| `DriverService.cs` | `pnputil` staging/binding and ASIO registration |
| `Pnp.cs` | PnP / driver-store scan |
| `CatalogLoader.cs` | Embedded catalog + payload extraction |
| `tools/build_catalog.py` | Regenerates the catalogue from installed drivers |
| `tools/build_payload.ps1` | Copies vendor folders and builds `payload.zip` |
