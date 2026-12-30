# Universal Console ASIO (WinUSB)

A vendor-independent ASIO 2.3 driver for USB Audio Class 2 consoles. It talks to the console through Microsoft's in-box **WinUSB** driver, parses the console's own UAC2 descriptors, controls its clock, and streams isochronous audio directly into an ASIO host.

No console vendor `.sys`, INF, control panel, Thesycon build, licence or ASIO driver is used.

![Panel](panel.png)

## What works

- Enumerates UAC2 devices through SetupAPI and opens them through WinUSB.
- Reads the raw configuration descriptor and selects the highest-channel input/output streaming alternates, exactly like the LiveRig Android direct-USB path.
- Sets the UAC2 clock sample rate (or accepts the console's fixed rate), including clock selectors.
- Streams isochronous capture/playback with WinUSB's isochronous API, including high-bandwidth packets and the UAC2 feedback endpoint.
- Exposes every channel as ASIO float32: 32x32, 48x48, etc.
- ASIO driver name: **Universal Console ASIO**.
- Standalone settings panel for console, sample rate and buffer size.

The generated INF covers the UAC2 catalogue: **100 VID/PID pairs / 79 models** across Behringer X-USB and WING, Klark Teknik DN32-LIVE/DN32-USB, Allen & Heath SQ, Soundcraft, PreSonus and Fender.

## Not supported

- **Behringer X-UF** (`VID_1397&PID_0006`). It is not UAC2; it uses Behringer's own protocol. Keep its vendor driver for that card.
- Vendor-specific mixing/routing/control pages. This driver streams audio and sets the sample-rate clock; it does not replace the console's remote-control app.
- Multiple consoles at the same time. One ASIO device instance owns one console.

## Install

### 1. Bind the console to WinUSB

The console has to stop using its vendor USB driver. The cleanest route is **Zadig**:

1. Connect the console.
2. Open Zadig, enable **List All Devices**.
3. Select the console's **audio interface** (the one with the audio endpoints), choose **WinUSB**, and press **Install Driver**.
4. Reconnect the console.

Alternatively install `inf\UniversalConsoleWinUSB.inf` with `install-driver.ps1`. That INF is unsigned, so Windows requires test signing or a signed catalogue; see the script's message. It also matches parent and `MI_00`-`MI_03` IDs, so on a composite device prefer Zadig and bind only the audio interface.

### 2. Register the ASIO driver

Run as administrator:

```powershell
.\register.ps1
```

This writes:

```
HKLM\SOFTWARE\Classes\CLSID\{B7E3F4A1-6C2D-4E8F-9A1B-2C3D4E5F6071}\InprocServer32
HKLM\SOFTWARE\ASIO\Universal Console ASIO
```

### 3. Configure

Run `UniversalAsioPanel.exe`, press **Refresh**, select the console, choose the sample rate and ASIO buffer, and press **Save**.

### 4. Use it

In LiveRig or any ASIO host, choose **Universal Console ASIO**. If the host was already running, restart its audio engine.

## Build

Requirements: Windows 10/11 x64, Visual Studio 2022 Build Tools with the C++ workload, CMake, Ninja, and the Windows 10/11 SDK.

```powershell
.\build.ps1
```

or manually:

```powershell
cmd /c build.bat
```

The ASIO SDK headers are in `include\asio` (GPL-3.0, from the Steinberg ASIO SDK shipped with JUCE). The UAC2 parser is the same plain-C++ parser used by LiveRig (`src\UsbDescriptors.h`).

Outputs:

```
build\bin\UniversalAsio64.dll
build\bin\UniversalAsioPanel.exe
build\bin\UsbDescriptorTest.exe
build\bin\AsioComTest.exe
```

`build.ps1` also stages `dist\UniversalAsio\` and `dist\UniversalAsio-v1.0.zip`.

## Tests

`UsbDescriptorTest` checks the UAC2 parser against synthetic descriptors for 32x32, 48x48, 3-byte samples, float, vendor-class-carrying-audio, X-UF-style and UAC1 devices. It passes.

`AsioComTest` loads the DLL through `LoadLibrary`, calls `DllGetClassObject`, creates the ASIO object, and queries name/channels/buffer. With no console bound to WinUSB it correctly reports `init: false` and a clear error message.

The streaming half still needs a real console: this machine has no console connected and no UAC2 device bound to WinUSB, so the WinUSB isochronous path and feedback handling are compiled but not hardware-validated.

## Files

| Path | Purpose |
|---|---|
| `src/AsioDriver.cpp` | ASIO `IASIO` implementation and COM object |
| `src/DllMain.cpp` | `DllGetClassObject`, registration, exports |
| `src/UsbEngine.cpp` | WinUSB isochronous capture/playback, rings, ASIO callback pump |
| `src/UsbDevice.cpp` | SetupAPI enumeration, WinUSB open, descriptors, UAC2 clock requests |
| `src/UsbDescriptors.h` | UAC2 descriptor parser |
| `src/Panel.cpp` | Console/rate/buffer settings panel |
| `inf/UniversalConsoleWinUSB.inf` | Generated WinUSB binding for every UAC2 console |
| `tools/gen_inf.py` | Regenerates the INF from the driver-hub catalogue |

## Limits / notes

- The ASIO driver is a user-mode COM DLL. It does not need a signed kernel driver; it needs WinUSB bound to the console and administrator rights once for registration.
- WinUSB is Microsoft's transport and ASIO is the host API. There is no console-vendor dependency, but Windows itself is the platform dependency.
- The isochronous write path sends 1 ms packets and follows the feedback endpoint when present. Some consoles use unusual packet layouts; if a console produces dropouts, try 256/512-sample buffers and check `C:\ProgramData\UniversalAsio\universal-asio.log`.
- The panel lists only UAC2 devices that are already bound to WinUSB. If the list is empty, bind the console first.
- `register.ps1` registers the 64-bit driver. A 32-bit host needs a 32-bit build of the DLL; the source is portable but the current build is x64.

## Licence

GPL-3.0, matching LiveRig. ASIO SDK headers: see `include\asio\LICENSE.txt`.
