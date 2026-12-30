# LiveRig Host

A lightweight live plugin host for Windows (and, experimentally, Android), in the spirit of LiveProfessor:
**no channel or insert limit** (the computer is the limit), ASIO, VST3, AES67 network audio, and a rack UI built for running a show
rather than editing one.

**Download:** the [latest release](https://github.com/Proveyron/liverig-host/releases/latest) has
`LiveRigHost-<version>-win64.zip` (the app, the Android APK and the **full pt-BR manual as a PDF**) and the
Android APK on its own.

- **One 5 MB `.exe`**: no installer, no runtime. It starts in about a second and idles at almost no CPU.
- **Multi-core**: channels are processed in parallel on a pool of realtime worker threads. Channels with nothing
  routed and no plugins cost nothing.
- **Host overhead**: 128 routed channels with no plugins use **2% DSP, under 1% CPU and 164 MB of RAM** (see [Stress test](#stress-test)).
- **Two views**: the **Rack** (one row per channel and its insert cards) and the **Mixer** (every channel as a strip
  with its inserts, fader and meter). Switch with the Rack / Mixer buttons or Ctrl+M.
- **Fine fader mode**: Ctrl+Shift+F (or Menu → Ferramentas) makes fader drags less sensitive; the top bar blinks
  **FINE MODE**. The sensitivity factor starts at 0.7 and can be changed in the same menu.
- **Built-in plugins**: LiveRig EQ15 (15 bands + HPF/LPF), GEQ31 (31-band graphic EQ), Comp and Gate (with
  sidechain), compiled into the exe and the APK. Nothing to install, and they work the same on both.
- **20 analog-style plugins** inspired by classic studio hardware (compressors, EQs, preamps, tape, plate, tape
  echo, spring), each with its own drawn front panel, in the exe and the APK. See [Analog-style plugins](#analog-style-plugins).
- **10 classic reverbs** inspired by the great digital halls and rooms, a gated/reverse unit, a room simulator and
  a real echo chamber, with drawn panels (LED/LCD readouts, faders). See [Classic reverbs](#classic-reverbs).
- **Per-insert Mix** (dry/wet, latency-aligned) and **per-insert sidechain** from any other track's input.
- **Multi-track editing**: select several tracks and fader, mute, bypass, inserts and chains apply to all of them.
- **AES67 network audio** (experimental): Dante gear in AES67 mode, without Dante Virtual Soundcard.
- **Android version** (experimental): the same rack and mixer with USB audio interfaces and AES67.
- **Manual**: a step-by-step guide in Brazilian Portuguese, with screenshots, shipped as a PDF in every release
  ([source](docs/manual/manual.html)).
- **UI in Brazilian Portuguese**. IN, OUT, Chains and I/O stay in English.

![Rack](docs/screenshots/rack.png)

---

## Features

### Rack

One row per channel. On the left is the **channel card**:

| Part | What it does |
|---|---|
| Number tab | Shows the channel's colour. Click to select the channel, drag (it or the name) to reorder, double-click to pick a colour. |
| Name | Click to select, double-click to rename. |
| Gain | Mouse wheel changes it in 0.5 dB steps (Shift for 0.1 dB). Double-click resets it to 0 dB. |
| IN / OUT | Routing. |
| ST | Switches the channel to stereo. |
| M | Mute. |
| Input meter | One wide meter on mono channels, L and R on ST channels. |

To the right are the **insert cards**: ten fill the width, and there is exactly one **+**, right after the last plugin, so a track can hold as many as it needs. A track with more than ten scrolls its own insert strip sideways (Shift+wheel, a sideways wheel/trackpad, or dragging an empty slot); a fade and an arrow show which side has more. Each card shows a still of the plugin's own editor at full brightness (dimmed only when bypassed),
with a black ribbon on top holding the power button (bypass), the plugin name and one label (OFFLINE, BYPASS, `Mix NN%` or the latency).
Small tags at the bottom show the LiveRig preset and the sidechain source (`SC: <track>`).
- Click a card to open the plugin editor.
- Drag a card to move it to any slot or channel.
- Right-click a card for its menu.

The rack scales in proportion so ten inserts always fill the window width (eight, larger, on a touch tablet). Only the rows in view are painted, and meters repaint just their own pixels.

| Empty session | Add track (always below the last channel) |
|---|---|
| ![Empty](docs/screenshots/empty.png) | ![Add row](docs/screenshots/add-row.png) |

New sessions start with no channels. Click **+** to add one, or use **Adicionar itens** (Ctrl+N, Menu) to add
several tracks, buses, groups, mute groups, aux returns or matrices at once. A new channel starts as mono, with
input N routed to output N when the device has that channel.

![Add tracks](docs/screenshots/add-tracks.png)

### Mixer

Every channel side by side in one row that scrolls sideways. Each strip has, from top to bottom:
- the colour tab and name (click to select, double-click the tab for colours, double-click the name to rename,
  right-click for the channel menu)
- its **inserts** (60% of the height, room for ten; more scroll inside the strip with the wheel or by dragging an empty one): the plugin's still under a dark veil, a power dot for bypass. Click an insert to open the tabbed insert modal already focused on that slot; the selected plugin opens in a separate centred modal above it, at the plugin's own UI size and following it when the plugin resizes. Aux sends appear as extra tabs. Right-click for the slot menu.
- a **fader** from -inf to +12 dB (40% of the height), with a console-style scale and a square cap. Drag it
  (Shift for fine moves), click the track to jump, double-click for 0 dB, or use the mouse wheel (Ctrl for 0.1 dB).
- a **post-fader meter** (one bar on mono channels, L and R on ST or mono-to-2-OUT channels) with a 0 dBFS mark
- the gain in dB and **M** (mute)

A **+** strip after the last channel adds a channel.

Control groups move their member faders together using dB offsets; in a bus SOF they adjust that bus's sends,
not the main output. **Matrizes** are bus-like output strips for physical feeds: each one receives the Main LR and
every bus at -inf (raise the source fader, with PRE/POST per send), passes its inserts, then goes to its own output
patch. The **Matrizes** top-bar button opens a card picker; tapping a card selects that matrix's SOF and shows
the masters. The usual filters and Main/bus SOF buttons keep working normally. Mute groups have no mixer strip:
**Grupos de mute** shows the groups as cards with their full names, like the member binders; tap a card to activate
its group, long-press (or right-click) for **Editar membros** and
**Remover**, and **Novo grupo** creates one. Member M buttons blink while group-muted, and the gear indicates an
active mute group.

![Mixer](docs/screenshots/mixer.png)

### Selecting tracks

In the rack or the mixer:
- **Click** a channel's name or number tab to select it.
- **Shift+click** selects the range from the last channel clicked (including in the mixer).
- **Ctrl+click** adds or removes one channel.
- **Esc** (or **Limpar seleção** in the channel menu) clears the selection. **Selecionar todos os canais** selects
  them all.

Done on any selected channel, these apply to **every selected channel**:

| Action | What happens |
|---|---|
| Fader / gain | All selected faders move by the same amount and keep their offsets (drag, wheel, double-click for 0 dB) |
| Pan | All selected tracks pan by the same relative amount; double-click centers them |
| Mute | All selected channels mute or unmute together |
| Colour | Applies to every selected channel |
| Bypass | The same slot is bypassed on every selected channel that has a plugin there |
| Add an insert | The plugin goes into the same slot on every selected channel (replacing what was there); the editor opens for the channel you clicked |
| Remove an insert / remove all plugins | Removed from every selected channel |
| Load a chain | **Carregar chain nos N canais selecionados…** loads the chain onto all of them |

Input/output routing, stereo mode, PRE/POST send taps and aux-send editing remain per-channel.

| Selected in the rack | Picker for a selection |
|---|---|
| ![Selection](docs/screenshots/selection.png) | ![Picker for a selection](docs/screenshots/picker-selection.png) |

### Plugin picker

Click an empty slot (**+**) to open it.

| Hover shows the still | Sections fold | Search |
|---|---|---|
| ![Picker](docs/screenshots/picker.png) | ![Folded](docs/screenshots/picker-folded.png) | ![Search](docs/screenshots/picker-search.png) |

![Estimated latency](docs/screenshots/picker-latency.png)

- **Sortable columns**: click **NOME**, **TIPO**, **LATÊNCIA** or **FABRICANTE** to sort, and again to reverse.
  Sorting by type keeps the type sections; any other column gives one sorted list. Favorites stay on top, and
  plugins with unknown latency go last.

  ![Sorted by latency](docs/screenshots/picker-sort.png)
- **Search** matches name, maker or type, with every word required. Use Up/Down and Enter to pick, Esc to close.
- **Grouped by type**: Dinâmica, EQ, Reverb, Delay, Modulação, Distorção e saturação, Afinação, Restauração,
  Espacial, Análise, Instrumentos, Outros. The type comes from the plugin's VST3 category, or from its name when
  the category is missing. Click a section header to fold it.
- **Favorites**: click the star on a row (or right-click the row). Favorites are listed first.
- **Todos / Mono / Estéreo** hides the other build of the same plugin ("C6 Mono" / "C6 Stereo"). It starts on the
  channel's own format. Waves "Mono/Stereo" plugins (mono in, stereo out) count as mono.
- **Estimated latency** next to each plugin's name (amber when it adds delay), and in the preview. LiveRig records
  the latency every plugin reports when it loads and keeps it in `latency.txt`, so it is known before you insert it.
- **Hover preview**: the plugin's still, maker, type, format, version and latency.

### Plugin editors

A plugin's editor opens inside the main window, in the same dark panel as every other dialog, sized to the
editor (and following it when the plugin resizes itself). Esc or a click outside closes it. Resizable editors
that are bigger than the window are shrunk to fit. OpenGL/Direct3D editors such as Waves work.

![Editor](docs/screenshots/editor.png)

### Plugin stills

The first time a plugin's editor opens, LiveRig waits until it has drawn, then grabs a still once. The still is
kept in `Stills\`. To collect them all at once, use the **Plugins** dialog (below): **Abrir só os que faltam** opens
the plugins missing a still or a latency, **Abrir todos** opens every plugin and takes its still again.
- Each plugin is loaded on a temporary channel with no input or output, so the rest of the rig keeps playing.
  The channel is removed at the end.
- Progress shows in the status bar and on the editor panel. Esc or a click anywhere stops the run.
- If a plugin crashes the app, it is noted in `stills-skip.txt` and the next run skips it.

![Capturing](docs/screenshots/capture.png)

### Plugins dialog

The **Plugins** button opens:
- **PASTAS VST3**: the folders to scan. **Adicionar pasta…** adds one, **×** removes one. Missing folders are
  shown in amber.
- **Procurar novos plugins** scans for plugins not in the list yet; **Reescanear tudo** scans every file again.
  A progress bar shows the file being scanned. Plugins whose file is gone, or whose folder was removed from the
  list, are dropped. Files that fail to load are listed.
- **STILLS E LATÊNCIA**: how many plugins have a still and a latency, and the two buttons to open them.
- **Lista completa…** opens JUCE's full plugin list.

![Plugins dialog](docs/screenshots/plugins.png)

### Channel menu

Right-click a channel card. The menu has:
- Rename
- Colour: 16 colours, shown on the channel tab, the card tint and a line under its plugins. **Escolher cor…**
  (or double-clicking the number tab) shows them as a grid.

  ![Colours](docs/screenshots/colours.png)
- Stereo (ST) and Mute
- Reset gain
- Save / Load chain
- Remove all plugins
- Delete channel
- Select all channels / Clear selection

The menu header shows the channel's total plugin latency and its chain.

![Channel menu](docs/screenshots/track-menu.png)

### Routing

- **Mono channel**: one input, one output.
- **ST channel**: left and right are picked independently, so any two device channels work (for example 1/9).
  There is no pairing to the next channel.
- **Mono to 2 OUT**: in the OUT menu, **Mono para 2 OUT (L/R)** keeps a mono channel's single input but sends it
  to two outputs, picked independently. This is useful for mono sources with a stereo reverb or delay at the end
  of the chain. It is off by default.
- Long device lists are split into groups of 16.

![Output menu](docs/screenshots/io-menu.png)

### I/O matrix

The **I/O** button opens a checkerboard of channels (rows, in rack order) against device channels (columns),
with **IN** and **OUT** tabs.
- Click a square to route a channel there, or click it again to clear it.
- On an ST or mono-to-2-OUT channel, left-click sets L and right-click sets R.
- Headers stay pinned while scrolling, and the row and column under the mouse light up.

| IN | OUT |
|---|---|
| ![Matrix IN](docs/screenshots/matrix-in.png) | ![Matrix OUT](docs/screenshots/matrix-out.png) |

### Plugin presets

These are stored by LiveRig and work independently of each maker's own preset system. Right-click a plugin card
for **Salvar preset… / Carregar preset / Excluir preset**. The preset in use shows at the bottom of the card.

![Slot menu](docs/screenshots/slot-menu.png)

### Chains (processing chain presets)

A chain stores all the inserts of a channel, with every plugin's settings.
- **Save** a chain from the channel menu (**Salvar chain…**).
- **Load** one from the channel menu (**Carregar chain…**) or with the **Chains** button in the top bar.

The browser has a search box (matching chain names and the plugins inside them) and a preview of the chain's
slots with their stills. It can load the chain onto a channel or add it as a new channel named after the chain.

| Save | Browse |
|---|---|
| ![Prompt](docs/screenshots/prompt.png) | ![Chains](docs/screenshots/chains.png) |

### Sessions

The **Sessão** menu has:
- Nova sessão
- Abrir…
- Abrir recente (the last 10 sessions)
- Salvar
- Salvar como…
- Novo a partir de modelo (the `Templates` folder)
- Salvar como modelo…
- Mostrar pasta de sessões

Shortcuts: Ctrl+N, Ctrl+O, Ctrl+S and Ctrl+Shift+S. The window title shows the session name. New and Open
offer to save the current session first. At startup the app reopens the last session used (from its autosave
snapshot); a first run starts on an empty rig with only the master bus. A **Soundcraft ui24r** template ships ready: 22 inputs, 10 buses, 10 matrices and 4 FX auxes. Its physical inputs are patched to the UI24R USB inputs 11-32 (`In 11`..`In 32`, zero-based 10..31).

When a UI24R is connected over the network (Menu → **Consoles** → Soundcraft → Ui → Ui24, or the green console LED), the top bar shows a blinking green console indicator and a **GAIN** button. GAIN switches the mixer to all input strips with the faders controlling the console's physical preamp gain in integer dB steps (-6..+57 dB); the normal channel fader returns when GAIN is switched off. Physical input gains are also reachable from a track's right-click menu and from the touch source menu.

The same **Consoles** menu contains the complete supplied catalogue grouped by manufacturer → series → model (13 families, 31 series, 109 public model entries). Models with a live protocol adapter are marked normally; the others are marked `(perfil)` and open their profile information.

## Chat (OpenCode Go)

`Menu` → **Chat (OpenCode Go)** opens an in-app assistant. Configure the API key, endpoint and model with **Config**; the default endpoint is `https://opencode.ai/inference/go/openai/v1/chat/completions` and the default model is `deepseek-v4.1-flash`. The key is stored in `chat.json` in the LiveRig data folder. Requests send a stable `x-opencode-session` ID (also stored there), which OpenCode Go requires for routing; existing configs with the older `/zen/go/` endpoint are migrated automatically. Chat responses are streamed: text appears as the model produces it, instead of waiting for the whole reply. **Reasoning** defaults to `Low` and can be changed to `Default`, `Medium`, `High` or `Max`.

The assistant is deliberately token-efficient:

- `liverig_read` — compact overview/channel/group/console reads.
- `liverig_cmd` — a compact command language; batch commands with new lines or `;`.
- `liverig_help` — exact grammar and target rules.

Example: `add track "Kick"; add track "Snare"; sel "Kick"; gain "Kick" -6; mute "Kick" 1; read channel "Kick"`.

Native plugin inserts are fully controllable:
`plugin load "Kick" 1 "LiveRig EQ15"`, `plugin params "Kick" 1` (optional name filter and line limit), `plugin set "Kick" 1 "Low Gain" "+3.0 dB"`, `plugin bypass "Kick" 1 1`, `plugin mix`, `plugin sidechain`, `plugin editor`, `plugin preset save`. VST3 parameters are exposed by the same API: `read vsts` lists installed plugins, then `plugin load`, `plugin params` and `plugin set` control them by name, 1-based index or `@normalized`. Factory VST programs are listed with `plugin programs` and selected with `plugin program <target> <slot> <index|name>`; saved LiveRig presets are listed with `plugin presets` and loaded with `plugin preset load <target> <slot> <name|path>`. If a VST does not translate display text, the command reports it and `@normalized` always works. `do <action> <json>` is the full automation-API escape hatch.

The chat is an operator, not a questionnaire: it executes the request immediately, never asks for confirmation, uses defaults for unspecified details and silently skips anything it cannot resolve. A first actionable message forces at least one tool call, and the prompt tells the model to batch the whole task into one or two `liverig_cmd` scripts.

**Push-to-talk**: choose an input in the chat panel, click **PTT** to start recording, then click again to stop and transcribe. A VU meter next to PTT shows the selected input level. LiveRig records locally and runs **faster-whisper** (open source, CPU/int8) through `tools/liverig_stt.py`; the recognized text is placed in the chat and sent to the LLM automatically. `Config` sets the Whisper model (default `large-v3-turbo`, which is much more accurate than `small` for Portuguese; `medium` and `large-v3` are also accepted), language (default `pt-BR`, mapped to Whisper's `pt` with a Brazilian Portuguese prompt) and reasoning effort (`Default`, `Low`, `Medium`, `High` or `Max`). Install the optional local STT dependency with `pip install faster-whisper`; the first use downloads the selected model, then runs offline.

Requests run on a background thread; tool calls and all state changes execute on the JUCE message thread. The chat supports up to 16 tool rounds per message; if the model is still calling tools, it makes one final request with tools disabled so the user always gets a text answer. It keeps the conversation context in the panel. The HTTP API remains available for external automation, but the chat itself uses the compact layer.

| Menu | Save before closing |
|---|---|
| ![Session menu](docs/screenshots/session-menu.png) | ![Save confirm](docs/screenshots/save-confirm.png) |

### Dialogs

Every dialog is a dark panel over a dimmed rack, the same style as the picker, with a bold **X** at the top right that closes it. Esc or a click outside also cancels;
Enter confirms. This covers prompts, confirmations, messages, plugin editors, and the audio and plugin panels.
Selected text in any text field shows as a blue band. Every dialog uses one set of metrics (from the group-member
binder): 16 px labels, 48 px high controls and 6 px gaps. Action buttons take their label's width (fit-content).
Every standard control (buttons, combo boxes, text fields, scrollbars, tick boxes) shares one 6 px corner radius.
Cards in a grid share one fixed width taken from the widest card, capped at the width that still fits six cards in a
row without horizontal overflow.

![Text selection](docs/screenshots/rename-select.png)

| Delete channel | Audio settings |
|---|---|
| ![Confirm](docs/screenshots/confirm.png) | ![Audio](docs/screenshots/audio.png) |

- **Áudio**: device type (ASIO, Windows Audio, WASAPI Exclusive/Low latency), device, active channels (up to
  256 in / 256 out), sample rate and buffer size.
- **Plugins**: folders, scanning, and capturing stills and latencies (see [Plugins dialog](#plugins-dialog)).
  A plugin that crashes the scan is blacklisted automatically on the next scan.
- **Rotear 1:1** sets every channel to mono, input N → output N.

### About

**Sobre...** in the Menu (or the gear menu on touch) opens **Sobre o LiveRig Host**:
- the version, build date, audio device, channel count, plugins (and how many have a still), processor and the
  data folder (**Abrir pasta** opens it)
- the keyboard and mouse shortcuts
- **Apoie o projeto**: LiveRig Host is free; donations go by Pix to the key **pix@lucas-audio.online**
  (**Copiar chave Pix** copies it)
- the author's Instagram, [@lucas.silva.audio](https://www.instagram.com/lucas.silva.audio) (**Abrir Instagram**)
- the open source libraries inside the app and their licences

### Offline plugins

A plugin in a session that can't be loaded here (not installed on this computer, or any Windows plugin on
Android) is kept as an **OFFLINE** card: audio passes straight through, and its saved settings are written back
unchanged when the session is saved, so they work again on a computer that has the plugin. The
**Alguns plugins não puderam ser carregados** dialog lists them and offers **Remover plugins não carregados**, which
deletes every OFFLINE slot (on all channels) and packs the remaining inserts.

### Recording

**Gravar** (top bar, and the gear menu on touch) records the audio device's inputs: one mono file per input (24-bit WAV, 24-bit FLAC, or MP3 at 128 to 320 kbps through shine; MP3 only at 32, 44.1 or 48 kHz),
named after it ("01 - Kick.wav"), in a new folder per take ("LiveRig 2026-11-03 21-14-05").

- **Folder**: *Music\LiveRig Recordings* on the PC, *Music/LiveRig* on Android (or the app's own folder where
  that can't be written). Escolher pasta picks another; on Android any folder in internal storage under Music,
  Download or Documents.
- **Inputs**: a tile per active input with a live meter; tap to choose, Todas / Nenhuma. The choice is remembered.
- **Transport**: REC, STOP and the running time, the free space and how long it lasts, a warning if the disk falls
  behind.
- **While recording all processing stops**: no plugins run, nothing is mixed and the outputs are silent, so the
  machine is only recording. The take goes on with the panel closed (the Gravar button shows the time). If the audio
  device changes, the take stops and keeps what was recorded.

The audio thread hands each block to a disk thread (about 6 s of buffer per file) and never waits on storage. See
[Source/Recorder.cpp](Source/Recorder.cpp); `--test-recorder <folder>` checks it.

### AES67 network audio (experimental)

**Áudio** > device type **AES67 (rede)** > the network interface (`AES67 - <IP>`). It's plain userspace code, so
it works the same on Windows and Android (with a USB Ethernet adapter).
- **Inputs**: every stream announced on the network with SAP/SDP (L16/L24, 48 kHz), in the order found, up to 64
  channels. Dante devices show up once their AES67 mode is on and a multicast AES67 flow exists. Streams are
  announced about every 30 seconds; pick the device again to pick up new ones.
- **Outputs**: **AES67 OUT 1-32**, sent as four 8-channel L24 multicast streams (1 ms packets, groups
  `239.69.<host>.1-4`, port 5004) named `LiveRig <computer> 1-8` ... and announced by SAP, so Dante Controller
  can subscribe to them.
- **Clock**: there's no PTP slave. Apps can't bind PTP's ports (319/320) on Android without root, so the device
  runs on a local timer. Each received stream plays out through an adaptive jitter buffer that follows its
  sender's clock (resampling within ±0.2%). Outgoing RTP timestamps follow the first received stream's media
  clock, which is PTP-based on Dante/AES67 senders; receive at least one stream from the Dante network when
  sending to it. Without one, timestamps count from a random start.
- **Dante proper** (Audinate's own protocol) isn't supported: it's closed. The open reimplementation
  ([Inferno](https://github.com/teodly/inferno)) needs a PTP daemon with privileged ports and clock syscalls,
  which Android's app sandbox blocks unless the phone is rooted.

### Android (experimental)

`LiveRigHost-<version>-android.apk` (arm64, Android 8.0+). Install it by allowing installs from your browser or
file manager, and allow the microphone permission (Android's name for audio inputs).
- **The same rack, selection, colours, sessions and chains.** Landscape only.
- **Touch mode** (also on the PC with `--tablet`): no on-screen keyboard ever opens (no search boxes; track names,
  track counts and chain/preset names are picked from a grid of buttons), the plugin picker is a
  grid of cards with each plugin's picture (swipe to scroll, tap to pick, star for favourites), and a plugin
  window fills the whole screen, with a compact Mix in its title bar. Lists scroll with the finger and glide, and
  the audio settings are big buttons that open grids of choices (the buffer grid shows the useful sizes at once).
   In the touch mixer the colour ribbon carries the channel name and opens a modal with every insert as a square still card (six per row), so the faders keep their travel on a tablet. The gear menu includes persistent mute groups; active groups blink their member M buttons and gear indicator.
- **Touch gestures in the rack**: swipe up/down to scroll the tracks and sideways over a track's inserts to
  scroll them, both with a glide that slows down (a touch stops it); tap to act; long-press a card or a track
  to light it up, then lift for its menu or move to reorder. Immersive full screen (no status or navigation bar).
- **Tablet layout, landscape only**: eight larger inserts per row, and a top bar holding the LiveRig mark,
   **Rack**/**Mixer**, every mixer filter, **Views**, a dedicated **Mute groups** button and the gear. The gear opens status, Rack/Mixer, Views, sessions
   and tools. A 9" 1340 x 800 tablet is the reference screen. SOF buttons match strip width and use half height/type
   on touch. Android's UI is scaled up on mdpi screens so the controls stay finger-sized (the PC preview is
   `--tablet`, 1340 x 800 at that scale). Portrait is not supported.
- **Remote**: the tablet is a controller only. Remoto > **Controlar outro aparelho** takes over a PC's LiveRig
  (the PC is always exposed on the network, with no "allow" step); a tablet is never exposed to be controlled.
  The touch gear menu uses large rows and keeps each section title above its items.
- **Drawing on the GPU**: the UI renders through OpenGL ES, and insert cards are drawn from pictures pre-scaled to
  their slot (rounded corners baked in), so scrolling is a blit instead of resampling every still.
- **Audio**: USB audio class interfaces through Oboe/AAudio (how many channels show up depends on the interface
  and the phone), the phone's own audio, and AES67 over a USB Ethernet adapter.
- **USB (direto)** (experimental): LiveRig's own USB Audio Class 2.0 driver, past Android's channel limit (8, or
  24 on recent phones), so a mixer's USB card gets every channel: Soundcraft Ui24R (32x32, tested),
  Behringer X-USB and X-LIVE, Midas DN32-USB, Klark Teknik DN32-LIVE, Behringer WING (48x48), Allen & Heath SQ
  (32x32 at 96 kHz), PreSonus StudioLive (Series III, SE, AR, 16.0.2), PreSonus/Fender Quantum, Studio, AudioBox and Revelator, and any other class-compliant USB Audio 2.0 device. A console that runs its
  own clock (read-only to the computer) is taken at its rate, and clock selectors (internal / word clock) are
  followed. The Behringer X-UF may use a protocol of its own (its Windows driver isn't a class driver); if it does,
  LiveRig says so when it is chosen. It opens the device through
  the USB host API (Android asks for permission the first time), detaches the system's driver, reads the
  descriptors (the streaming settings with the most channels, the clock source), sets the sample rate and streams
  with isochronous transfers through usbdevfs; playback follows the device's feedback endpoint or the capture
  rate. See [Source/UsbAudio.cpp](Source/UsbAudio.cpp).
- **Plugins**: all 24 [built-in plugins](#built-in-plugins) are in the APK, with their panels. LiveRig on Android also hosts
  **VST3 plugins built for Android** (see [VST3 on Android](#vst3-on-android)). Windows VST3 plugins can't run there, free or paid: they're x86-64 Windows
  programs and phones are ARM. They open as OFFLINE cards that keep their settings. Running them would mean
  emulating x86 Windows (Box64 + Wine, as Winlator does) inside the app, with live-audio latency; that isn't
  implemented. Licensed plugins (iLok, Waves, UAD) wouldn't work outside the computer they're activated on anyway.
### Built-in plugins

LiveRig's own processors (GPL-3.0, [plugins/](plugins)), compiled into the exe and the APK as a plugin format
of their own (`LiveRig`), so there is no VST3 to install on either. They show up in the picker under the vendor
**LiveRig** and open with a drawn panel, with the Mix bar below: EQ15 has a large response curve with a draggable
dot per band (sideways = frequency, up/down = gain) and one set of Gain/Frequency/Q knobs for the band picked by
its dot or by the Low/2-6/High/HPF/LPF buttons; GEQ31 has 31
faders; Comp and Gate a row of knobs, the sidechain switch and a reduction meter.

![LiveRig EQ15](docs/manual/img/analog/EQ7.png)
![LiveRig GEQ31](docs/manual/img/analog/GEQ31.png)

| Plugin | What it is |
|---|---|
| **LiveRig EQ15** | 15 bands (low shelf, 13 peaks, high shelf; frequency, gain ±18 dB, Q or slope), output, plus **HPF** and **LPF** at 12, 24, 36 or 48 dB/oct (Butterworth cascades). Band 1 can be a high-pass and band 15 a low-pass instead (12–48 dB/oct at the band's frequency). |
| **LiveRig GEQ31** | 31-band graphic EQ on the ISO 1/3-octave centres, 20 Hz to 20 kHz, ±30 dB per band (on a phone: three centred rows of 10, 10 and 11), adjustable bandwidth and output gain. The RTA is drawn behind the faders (each band's level at its fader), and the loudest band's fader glows red, for ringing out a system. |
| **LiveRig Comp** | Feed-forward compressor: threshold, ratio, attack, release, soft knee, makeup, mix, key HPF and an external sidechain. The plot shows the threshold and the knee. |
| **LiveRig Gate** | Gate with range, attack, hold, release and hysteresis; key from itself or a sidechain, with key HPF/LPF. The plot shows the threshold and the range. |
| **LiveRig Denoise** | Voice noise suppression with Xiph's RNNoise, after the controls of [noise-suppression-for-voice](https://github.com/werman/noise-suppression-for-voice): VAD threshold (silences what isn't voice), VAD grace, retroactive grace (delays the output so word starts aren't cut; adds that latency) and mix. 10 ms latency; other sample rates are resampled to 48 kHz. |
| **LiveRig DeFeedback** | Adaptive feedback (howl) suppressor, zero latency: finds howls (narrow, harmonic-free, steady, growing peaks) and places up to 24 narrow notches, deepening a notch while its howl persists; the notches show on the RTA. Sensitivity, depth per step, max depth, Q, notch count; Auto / Travar (keep the notches) / Limpar (clear). Ported from [audiojs/defeedback](https://github.com/audiojs/defeedback). |

The DSP is plain C++ with no framework (`plugins/<name>/*Dsp.h`, biquads in `plugins/common/LrDsp.h`). The
same sources also build as VST3s against Steinberg's SDK (`plugins/<name>/*Vst3.cpp`) for other hosts and for
the [VST3 on Android](#vst3-on-android) path; releases don't ship those. A session saved on the phone loads the
same settings on the PC.

[plugins/test](plugins/test) loads the four VST3 builds through JUCE's host (the code LiveRig uses) and checks
parameters, saved state and the response: the EQ15 boost and its HPF (-3.01 dB at the cutoff, -72 dB three octaves
down at 24 dB/oct), a GEQ31 band at +6.00 dB, the compressor's gain reduction and the gate opening on its
sidechain.

### Analog-style plugins

Twenty more built-in plugins, each modeled on the control set, ranges and behaviour of a classic studio unit
(attack/release times and their program dependence, knee and ratio curves, EQ shapes, tube/transformer/tape
saturation), with a front panel drawn by LiveRig in the same spirit: knobs of the period, printed scales,
bat-handle switches, push-button rows, VU and LED meters, lamps and reels. No brand names, logos or third-party
artwork are used; the names are LiveRig's own.

| Plugin | Inspired by | Controls |
|---|---|---|
| LR Opto Leveler | tube optical leveler | Gain, Peak Reduction, Compress/Limit, HF emphasis, meter |
| LR FET 76 | FET limiting amplifier | Input, Output, Attack/Release 1-7, Ratio 4/8/12/20/All, meter |
| LR Riff Comp | three-control guitar compressor | Threshold, Attack, Output; the ratio (infinite 18 dB down), knee, makeup and release follow the threshold, then a 0 dBFS limiter |
| LR VariMu 670 | stereo variable-mu tube limiter | Input, Threshold, DC Threshold, Time Constant 1-6, L/R or Lat/Vert |
| LR VariMu Master | mastering variable-mu compressor | Input, Threshold, Attack, Recovery, Output, Comp/Limit, HP SC, Link |
| LR Bus G | console bus compressor | Threshold, Ratio 2/4/10, Attack, Release (Auto), Make Up |
| LR OverEasy 160 | RMS VCA compressor | Threshold, Compression to inf:1, Output, OverEasy, meter |
| LR Distress | character compressor | Input, Attack, Release, Output, 8 ratios to Nuke, Dist 2/3, detector HP |
| LR Tube Leveler 100 | tube leveling amplifier | Gain, Threshold, Attack, Release, meter |
| LR Bus 33 | British console compressor/limiter | Limiter and compressor sections, auto recoveries, Gain |
| LR De-Ess 902 | split-band de-esser | Threshold, Frequency, Range, HF only/Wideband, Listen |
| LR Passive EQ 1A | passive tube program EQ | Low boost/atten (the bump-and-dip), high boost/bandwidth, high atten |
| LR Passive Mid 5 | passive tube midrange EQ | Low peak, dip, high peak, stepped frequencies |
| LR British 73 | class-A preamp/EQ | Drive, HPF 18 dB/oct, stepped low/mid, 12k shelf, phase, output |
| LR Proportional 550 | 3-band proportional-Q EQ | Stepped frequencies and gains, peak/shelf, band filter |
| LR Console E | console channel strip | HPF/LPF, 4-band EQ with Q and bell, channel compressor, output |
| LR Tube Pre | tube preamp | Drive, Level, low/high shelves in 3 dB steps, input impedance, polarity |
| LR Tape 800 | two-track tape machine | Speed, Input, Output, Bias, formula, wow and flutter, hiss (2 ms latency) |
| LR Plate 140 | studio reverb plate | Decay, Pre-delay, Damping, Low cut, Width, Mix |
| LR Spring Tank | spring reverb | Dwell, Decay, Tone, Low cut, Mix |
| LR Space Tape Echo | three-head tape echo with spring | Mode 1-12, Repeat Rate, Intensity, Bass, Treble, echo/reverb volumes, Wow |

![LR Opto Leveler](docs/manual/img/analog/OptoLeveler.png)
![LR FET 76](docs/manual/img/analog/Fet76.png)
![LR Passive EQ 1A](docs/manual/img/analog/PassiveEq1A.png)
![LR Tape 800](docs/manual/img/analog/Tape800.png)

The DSP is plain C++ in [plugins/analog](plugins/analog) (`Dynamics.h`, `Equalizers.h`, `TapeSpace.h`, shared parts in
`AnalogKit.h`): each unit declares its controls as a table and runs per-sample models (opto cell with two-stage
release, program-dependent vari-mu, true-RMS VCA, Dattorro plate, dispersive spring, three-head tape loop...).
The panels are vector drawings in [Source/HardwarePanel.cpp](Source/HardwarePanel.cpp), laid out per unit in
[Source/HardwareSpecs.cpp](Source/HardwareSpecs.cpp); they scale to any size (the phone included) and also give the
plugin cards their pictures.

Tests:
- [plugins/test/AnalogDspTest.cpp](plugins/test/AnalogDspTest.cpp) (plain C++): defaults near unity, 40 random
  settings on loud noise stay finite, parameter texts round-trip, and each unit's behaviour (e.g. 12.72 dB of
  reduction where 12.75 is expected on the RMS compressor, the EQ boosts and cuts at their frequencies, an 18 dB/oct
  high-pass, the plate's RT60 against its Decay, the tape latency and head bump, the echo at 120 ms), plus CPU cost
  (0.1-0.4% of a core each).
- `"LiveRig Host.exe" --test-builtins <folder>` checks all 24 built-in plugins through the real plugin format:
  creation, mono and stereo audio, every choice's text, state round trip, the panel at full and half size, the
  card still. It writes each panel as a PNG and a report.

### Classic reverbs

Ten reverbs on one engine ([plugins/analog/Reverbs.h](plugins/analog/Reverbs.h)): an 8-line feedback delay network
with Hadamard mixing, per-line bass/mid decay around a crossover and treble damping in the loop, modulated delay
lines, input diffusion, early reflections, pre-delay and, for the vintage units, their bandwidth and converter grit
(sample-and-hold rate and bit depth). The gated and reverse programs use a tap cloud (48 jittered taps under an
envelope). Mix follows the hardware's balance law (dry at full up to 50 %).

| Plugin | Inspired by |
|---|---|
| LR Hall 480 | the large-frame digital hall (random hall), controlled from a slider remote |
| LR Vintage 224 | the first-generation studio digital reverb (separate bass/mid decay) |
| LR Digital 250 | the first studio digital reverberator, with its coloured levers |
| LR NonLin 16 | the 80s rack reverb of the gated drum sound (NonLin, Reverse) |
| LR Room 2016 | the dense stereo room of a classic effects processor |
| LR Room Sim QR | the room simulator (room volume in m3, Freeze) |
| LR Rev 7 | the 80s digital reverb's classic programs |
| LR Concert 7 | the modern reference hall |
| LR Studio 6000 | the big-studio multi-engine's room types |
| LR Echo Chamber | a real reverberation chamber (speaker, microphones, send drive) |

Tested in [plugins/test/AnalogDspTest.cpp](plugins/test/AnalogDspTest.cpp): the measured RT60 of each against its
decay setting, the level at the defaults and fully wet on noise, the gated program's cut-off, the reverse program's
rise, and Freeze holding the room.

![LR Hall 480](docs/manual/img/analog/Hall480.png)

### VST3 on Android

Android 10 and later only load native code from inside an app's own package, so a plugin can't just be copied
to the phone. The workflow:
1. Build the plugin for **Android arm64** against the VST3 SDK, **without JUCE inside the plugin** (a framework
   copy can't start inside another app's process). `plugins/common/LrPlugin.cmake` is a template; most open-source
   VST3s that build on Linux need only the NDK toolchain.
2. `tools/build_android_plugins.ps1` builds everything in `plugins/` and drops each binary in
   `android/plugins-android/arm64-v8a/` as `libvst3_<Name_With_Underscores>.so`. Other plugins' `.so` files go
   there under the same naming.
3. Build the LiveRig APK: those libraries are packed in it and extracted on install.
4. On start, LiveRig links each one from a standard `<Name>.vst3/Contents/aarch64-linux/<Name>.so` bundle in its
   private folder and adds it to the plugin list. The picker on Android lists only plugins the phone can load.
5. Sessions travel both ways: a slot names its plugin by path, and when that path doesn't exist on this device
   LiveRig loads the same plugin (same format and VST3 ID) from where it's installed here.

JUCE only enables VST3 hosting on desktop platforms. `tools/patch_juce_android_vst3.py` lets it use its Linux
code path (dlopen, `ModuleEntry`) on Android and turns plugin editors off there (no window system to embed them
in); run it on the JUCE folder before building the Android app.

### Stays awake

While LiveRig runs the device never sleeps, so audio doesn't stall. On Windows, the system and screen are kept awake and Windows power throttling (EcoQoS) is off for LiveRig. On Android, the screen stays on, and a partial wake lock keeps the CPU running even with the screen off, which the direct USB driver needs.

## Open source libraries

| Library | Used for | Licence |
|---|---|---|
| [JUCE](https://juce.com) 8.0.12 | Framework: audio, UI, plugin hosting | AGPLv3 |
| Steinberg VST3 SDK | VST3 plugin hosting | MIT |
| Steinberg ASIO SDK | ASIO audio | GPLv3 (dual-licensed; used under the GPL) |
| HarfBuzz | Text shaping | Old MIT |
| SheenBidi | Bidirectional text | Apache 2.0 |
| libpng | PNG images (plugin stills) | PNG Reference Library v2 |
| zlib | Compression | zlib |
| libjpeg (IJG) | JPEG images | IJG |
| libFLAC, Ogg Vorbis | Audio codecs bundled with JUCE | BSD (Xiph.Org) |
| Oboe (Google) | Audio on Android (bundled with JUCE) | Apache 2.0 |
| shine | MP3 encoding for recording ([thirdparty/shine](thirdparty/shine)) | LGPL 2.0 |
| RNNoise (Xiph.Org, Jean-Marc Valin) | Voice noise suppression in LiveRig Denoise ([thirdparty/rnnoise](thirdparty/rnnoise)) | BSD 3-Clause |
| audiojs/defeedback (Dmitry Iv) | The DeFeedback algorithm, ported to C++ ([plugins/defeedback](plugins/defeedback)) | MIT |
| Barlow Semi Condensed, Share Tech Mono | The plugin panels' fonts ([resources/fonts](resources/fonts)) | SIL OFL 1.1 |
| Steinberg VST3 SDK (base, pluginterfaces, public.sdk) | VST3 builds of the LiveRig plugins | MIT |

All of them ship inside JUCE's source tree, with their full licence texts. ASIO and VST are trademarks of
Steinberg Media Technologies GmbH.

## Support

LiveRig Host is free. If it helps your shows, a donation by Pix is welcome: **pix@lucas-audio.online**.
Instagram: [@lucas.silva.audio](https://www.instagram.com/lucas.silva.audio).

---

## Stress test

### The Stress button

**Stress** (top bar; on touch, in the gear menu) measures how many plugins the device runs with the current audio device and buffer. The session is set aside and put back exactly as it was at the end. Tracks of 10 LiveRig plugins (EQ15, Comp, British 73, FET 76, Gate, Opto Leveler, Bus G, Passive EQ 1A, Tape 800, Plate 140) are added with a real input and no output, so nothing is heard: four tracks at a time while the DSP load is under 30%, two under 50%, then one. After each step it waits 1 s and measures the DSP load and dropouts for 1.5 s. It stops at 90% average, a 99% peak, any dropout, 1000 plugins, or a tap / Esc. It reports:

- **Safe limit**: the most plugins with the peak at or under 70% and no dropouts.
- **Most tested**: the last step, with its average and peak load.
- **Score**: the plugins it would carry at 100% average load, from the heaviest step measured.

Third-party plugins weigh differently; a bigger buffer carries more plugins at more latency. `--test-stress <file>` runs it without dialogs and writes the result to a file.

### Command line

The stress test is built into the app: `--stress <config>`. It adds channels in stages, puts a full 10-plugin
chain on every channel, then measures for 20 s per stage:
- DSP load (time spent in the audio callback as a share of the buffer period), average and peak
- process CPU
- private memory

Configs, CSVs and logs are in [`stress/`](stress). Machine: Intel Core i5-12450H (8 cores / 12 threads), 20 GB RAM,
Windows 10.

The chain on every channel: **SSLChannel, CLA-2A, C6, RDeEsser, CLA-76, REQ 6, dbx-160, RCompressor,
PuigTec EQP1A, L2** (all Waves, mono), rotated per channel.

**Realtek ASIO, 48 kHz, 528-sample buffer** (the driver's fixed size):

| Channels | Plugins | DSP avg | DSP peak | CPU (machine) | Cores busy | RAM |
|---:|---:|---:|---:|---:|---:|---:|
| 8 | 80 | 16% | 18% | 5% | 0.6 | 472 MB |
| 16 | 160 | 20% | 27% | 9% | 1.1 | 760 MB |
| 32 | 320 | 27% | 43% | 21% | 2.5 | 1.3 GB |
| 64 | 640 | 56% | 74% | 52% | 6.3 | 2.4 GB |
| 96 | 960 | **100%** | 100% | 94% | 11.3 | 3.5 GB |

At 96 channels (960 Waves instances) every core on the machine is busy, so the plugins are the limit, not the
host. With this chain, this laptop runs about **64 to 80 channels × 10 plugins**.

**Voicemeeter Virtual ASIO, 44.1 kHz, 512-sample buffer, 8 in / 8 out**, same chain:

| Channels | Plugins | DSP avg | DSP peak | CPU (machine) | RAM |
|---:|---:|---:|---:|---:|---:|
| 16 | 160 | 24% | 30% | 4% | 744 MB |
| 32 | 320 | 33% | 33% | 8% | 1.3 GB |
| 48 | 480 | 38% | 40% | 11% | 1.9 GB |
| 64 | 640 | 48% | 76% | 15% | 2.4 GB |
| 72 | 720 | 56% | 100% (one spike) | 18% | 2.7 GB |
| 80 | 800 | 58% | 73% | 22% | 3.0 GB |
| 88 | 880 | 63% | 74% | 23% | 3.2 GB |

Voicemeeter's engine was not running, and its driver clocked the host with far less CPU work per second than
Realtek. Compare its rows with each other, not with the Realtek table.

**Host alone (no plugins), Realtek ASIO:**

| Channels | DSP avg | CPU (machine) | RAM |
|---:|---:|---:|---:|
| 32 | 0.8% | 0.6% | 164 MB |
| 64 | 1.2% | 0.7% | 164 MB |
| 128 | 2.1% | 0.9% | 164 MB |

Notes:
- No dropouts (xruns) were recorded, because neither driver reports them to the host (`-1` in the CSV).
- No hardware console was connected. The drivers for SQ, WING, X32/X-USB, DN32-Live and the Soundcraft USB
  interface are installed, but a run on real 32–64-channel hardware is still to do.
- Dante Virtual Soundcard was installed but not active.

---

## Build

Requirements: Windows 10/11 x64, Visual Studio 2022 (or Build Tools) with the C++ workload, CMake 3.22+, Ninja.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

- Run the commands from a "x64 Native Tools" prompt, or call `vcvars64.bat` first.
- JUCE 8.0.12 is taken from `../deps/JUCE` when that folder exists; otherwise CMake downloads it.
- The ASIO SDK headers ship with JUCE.
- Keep the build folder path short: MSVC fails on very long paths (C1041/C1083).
- The app is built to `build/LiveRigHost_artefacts/Release/LiveRig Host.exe` and runs with no VC++ redistributable.

### Android

Requirements: JDK 17, Android SDK with NDK 28.1.13356709 and CMake 3.22.1, JUCE's Projucer (build it from
`deps/JUCE` with `-DJUCE_BUILD_EXTRAS=ON`, target `Projucer`), and Steinberg's VST3 SDK (`vst3_base`,
`vst3_pluginterfaces`, `vst3_public_sdk`, MIT) for the plugins.

```bash
python tools/patch_juce_android_vst3.py ../deps/JUCE
powershell -File tools/build_android_plugins.ps1 -Repo . -Sdk <vst3sdk> -Android android
Projucer --resave android/LiveRig.jucer
cd android/Builds/Android
gradlew assembleRelease
```

The APK lands in `android/Builds/Android/app/build/outputs/apk/release_/release/`. ASIO is off in the Android
build; everything else is the same source.

### LiveRig plugins as VST3 (optional)

The app doesn't need these: the plugins are compiled into it. To build the VST3s and run the test host:

```bash
cmake -S plugins/eq7 -B build-eq7 -G Ninja -DCMAKE_BUILD_TYPE=Release -DVST3_SDK=<vst3sdk>      # also geq31, comp, gate
cmake -S plugins/test -B build-plugin-test -G Ninja -DCMAKE_BUILD_TYPE=Release                     # test host
cl /O2 /std:c++17 /EHsc plugins/test/AnalogDspTest.cpp                                             # analog DSP test
```

### Manual

The manual is `docs/manual/manual.html` (pt-BR). Its screenshots are rendered by the app itself, on a separate
data folder with the demo session, so they never touch your rig:

```bash
powershell -File tools/manual_shots.ps1 -Exe "<LiveRig Host.exe>" -Out shots
powershell -File tools/build_manual.ps1 -Repo . -Shots shots
```

The second command copies the pictures into `docs/manual/img` and prints `Manual do LiveRig Host.pdf` with
Edge (or Chrome). Update the manual and rebuild the PDF with every release.

## Command line

| Option | What it does |
|---|---|
| `--session <file.liverig>` | Opens a session at startup |
| `--scan` | Opens the plugin list and scans for VST3 plugins |
| `--open <name>` | Loads the first plugin whose name contains `<name>` on the first channel and opens it |
| `--capture-stills [--quit]` | Opens every plugin in the session once so its still is captured |
| `--capture-all-stills <log>` | Captures the still and latency of every plugin missing one, on a temporary channel, then quits. Your rig is left alone. |
| `--stress <config>` | Runs the staged stress test. It never saves over your rig or audio settings. |
| `--manual-shots <folder>` | Renders every screen the manual shows to PNGs, then quits. Runs beside your own instance; use it through `tools/manual_shots.ps1`, which gives it a separate data folder (`LIVERIG_DATA`). |
| `--control [port]` | Opens a loopback-only JSON control socket (default 8093) for semantic UI/engine tests and LLM/MCP agents. No autosave in this mode. See `docs/AUTOMATION.md`. |

Stress config (one `key=value` per line):

```
type=ASIO
device=Realtek ASIO
buffer=128
rate=48000
stages=8,16,32,64,96,128
seconds=20
slots=10                     (optional: plugins per track, 1..10)
plugins=SSLChannel Mono;CLA-2A Mono;C6 Mono   (or "none" to measure the host alone)
out=C:\temp\report.csv
```

`tools/make_demo_session.py <plugins.xml> <out.liverig>` builds the demo session used for the screenshots.

## Files

Everything lives in `%APPDATA%\LiveRig Host` (on Android: `Android/data/online.lucasaudio.liverig/files/LiveRig Host`;
the `LIVERIG_DATA` environment variable points the Windows app at another folder):

| Path | Contents |
|---|---|
| `Sessions\*.liverig` | Sessions: channels, routing, colours, plugins and their settings |
| `last.liverig`, `session.txt`, `recent.txt` | The state restored at startup, its session, and recent sessions |
| `Chains\*.lrchain` | Chains (all the inserts of a channel) |
| `Presets\<maker - plugin>\*.lrpreset` | LiveRig plugin presets |
| `Stills\*.png` | Plugin editor stills |
| `favorites.txt` | Favorite plugins |
| `latency.txt` | Latency each plugin reported when it was last loaded (ms) |
| `stills-skip.txt` | Plugins that crashed while their still was being captured |
| `capture-log.txt` | Log of the captures started from the Plugins dialog |
| `plugins.xml`, `audio.xml`, `scan-crashed.txt` | Scanned plugins, audio device settings, scan blacklist |

## Limits (MVP)

- VST3 only (no VST2 or AU).
- No plugin delay compensation between channels. Each card shows its plugin's latency, and the channel menu
  shows the channel total.
- Plugins run in the host's own process. A plugin that crashes takes the host down with it.
- No MIDI and no snapshots/scenes yet.
- Android: only VST3s built for Android (see above); plugin editors there are generic controls; the AES67 clock
  follows received streams rather than PTP.

## Licence

GPL-3.0. LiveRig Host is built on the open-source edition of JUCE. See [LICENSE](LICENSE).
