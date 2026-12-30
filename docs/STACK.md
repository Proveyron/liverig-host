# LiveRig Host — stack and performance rules

The project's reference stack. Keep new work inside these constraints.

## Core / DSP
- C++20, no GC, no runtime type erasure in the audio path.
- Header-only DSP: `plugins/common/LrDsp.h`, `Eq7Dsp.h` (EQ15), `MagicMasterDsp.h`, `MagicDrumsDsp.h`.
- RBJ biquads, cascaded Butterworth, own radix-2 FFT.
- Per-channel state in fixed buffers; **no allocations in `process()`**; in-place processing.
- Pre-allocated ring/FFT buffers, `std::atomic` + `memory_order_relaxed` for meters and inter-thread flags.
- SIMD (`immintrin`) where it pays, scalar fallback elsewhere.

## Host / plugins
- JUCE for audio, UI, VST3 hosting and Android.
- Native plugins build on the VST3 SDK through `plugins/common/LrPlugin.h`.
- Built-ins run through LiveRig's internal PluginFormat (no VST3 overhead in the host).
- A built-in always wins over a scanned VST3 with the same name (prevents the generic slider UI).
- Windows: CMake + Ninja + MSVC 14.44. Android: NDK + Gradle.

## Real-time audio
- Audio callback: no allocations, locks, I/O, strings or UI work.
- Start on the default device immediately; saved ASIO opens **on a background worker** after the window is up.
- Switch to the saved device only after the driver opened successfully.
- Rate/buffer fixed before streaming; no reconfiguration inside the callback.

## UI / rendering
- Vector-drawn panels; no per-frame image loading.
- Faceplates cached in `Image` at the screen's physical density.
- Repaint only the affected control, not the whole panel.
- Reused components; destructive overlays only when they close.
- Barlow Semi Condensed + Share Tech Mono embedded (no runtime font I/O).
- One tabs-modal workflow shared by rack and mixer.
- One instance per dialog title; overlays opened below the insert tabs reuse the tabs backdrop.

## Communication / automation
- JSON-RPC over local TCP (`AutomationServer`).
- Compact batch commands to cut round-trips.
- Chat: SSE, bounded tool loop, final answer without tools.
- AI actions are silent by default; a window opens only when the user explicitly asks, and then above the chat.

## Tooling / build
- Projucer only to generate the Android project.
- Ninja for fast incremental builds.
- Headless tests: `--test-builtins`, `--test-recorder`, `--render-controls`.
- Startup profiles measured (audio device, plugins, stills).

## Avoid
- Opening ASIO on the message thread (25 s stall).
- A duplicate VST3 shadowing a built-in (generic UI).
- Allocations or full-panel repaints in the audio callback.
- Stacked modals and duplicate overlays.
- Loading fonts/images at first critical paint.
