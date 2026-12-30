# LiveRig test notes

Date: 2026-11-07
Build: Windows x64 Release, MSVC 14.44.35207; Android arm64 Release APK (Gradle 8.11, NDK 28.1)

## UI24R hardware pass (2026-11-09)

- Device: **Soundcraft USB Audio ASIO**, 48 kHz, 32 inputs / 32 outputs. With the UI24R ASIO panel set to minimum latency the driver opens a **64-sample** block (latency 112/112 samples); an earlier automatic setup opened 1152 samples, which is why the buffer must be verified after changing the driver panel.
- UI24R template and the current `last.liverig`/`ui24.liverig` were re-patched: physical input *n* now lands on `In n+10` (1-based **In 11..In 32**, zero-based 10..31), mono, outputs untouched.
- `tools/realworld_mvp_test.py --port 8093 --device "Soundcraft USB Audio ASIO" --require-device`: **85 checks, 0 failures**.
- Covered: device selection, 32x32 streaming, 22-track patch, fader/mute/pan/PAFL, EQ15 insert load+bypass+mix+remove, bus/aux/matrix sends, control groups, mute groups, SOF, insert overlay, session save/load with patch round-trip, 22-track 24-bit WAV recording (100224 samples each, 0 dropped blocks), add/remove track/bus/matrix, screenshot.
- Live inputs at the time were at noise floor (loudest about -79 dB); physical input 1 was confirmed working manually on the UI24R.
- UI24R network control: WebSocket `ws://192.168.1.27` verified. The console-mapped input 1 gain was read (14.9 dB, shown as **15 dB**), changed to 20 dB through the LiveRig fader path, verified on the console, and restored. Physical gains are integer dB only. The GAIN button, green connected-console LED, all-inputs gain view and per-channel/source-menu physical gain dialogs were verified.
- Console catalogue: `resources/consoles.json` imported from the supplied registry; **13 manufacturers, 31 series, 109 public model entries**. Menu → **Consoles** shows manufacturer → series → model. Selecting `Soundcraft → Ui → Ui24` opens the working Ui24R adapter; other profiles open their catalogue information and are marked `(perfil)` until their protocol adapter is added.
- Chat: local mock OpenAI-compatible endpoint verified the full loop: user message → compact `liverig_cmd` tool call → `read overview` result → second model request → assistant answer. The chat panel, configuration, transcript and tool execution were exercised. A real OpenCode Go API call was not made because no API key was provided in the test environment.
- Compact command layer verified directly: `read overview`, `ls track 3`, `gain "INPUT 1" -6`, `mute "INPUT 1" 1`, `read channel "INPUT 1"` and restore, plus `help`. This is the path the chat uses to minimize tokens.
- Native plugin control verified: loaded `LiveRig EQ15`, listed parameters (`Low Gain` etc.), set `Low Gain` to `+3.0 dB` through the chat command layer, read it back, and removed it. Group create/member/db, view create/use/item, bus stereo and `do read {...}` escape hatch were also exercised.
- VST3 control verified with `UADx 1176LN Rev E Compressor`: loaded, listed 2091 parameters with a name filter, set `Ratio` to `8:1`, set `Power` to `Off`, set `Attack` by `@normalized`, read values back, and removed it. `read vsts` lists installed plugins.
- OpenCode Go live chat verified against the real endpoint and API key: `HTTP 200`, and the embedded chat displayed `IA: ok` for a test prompt. The request now sends `x-opencode-session` (persisted in `chat.json`) and a `LiveRigHost/1.0` user agent; the default endpoint is `https://opencode.ai/inference/go/openai/v1/chat/completions`.
- Chat responses stream token-by-token over SSE, so the transcript updates while the model is still generating instead of waiting for the full response.
- A translucent overlay with an infinite spinner covers the transcript while an LLM request is running and disappears on success, error or tool-loop completion.
- Tool loop hardened: up to 16 rounds, the same tool call repeated three times is treated as stuck, and a final request with tools disabled forces a text answer instead of failing with “O chat não terminou a resposta”.
- Crash dump analysis identified the reported crash in `MixerView::paintStrip` while JUCE shaped a strip label. Every dynamic mixer label now passes through a null-string guard before `drawFittedText`, so a damaged/missing name can no longer dereference a null character pointer. Renaming, adding 22 tracks and moving rows with the mixer open no longer crashes.
- Reasoning defaults to `low` for new and existing configs; `Default` can be selected to omit the field.
- PTT is latched (click to record, click again to stop) and transcription has a Cancel button plus a 180 s timeout, so a stalled Python/model download cannot leave the chat stuck on "Transcrevendo..." forever.
- PTT has a live input VU meter beside the button; the meter follows the selected audio input while recording.
- Whisper defaults to `pt-BR`: the UI value is normalized to Whisper's `pt` code and sent with a Brazilian Portuguese initial prompt. A standalone transcription of the existing Portuguese test WAV returned the expected text.
- The default STT model is now `large-v3-turbo` (better Portuguese accuracy than `small`); existing `small` configs are migrated automatically. Tested with a generated pt-BR sentence: the transcription returned “Olá Live Rig! Coloque o bumbo em menos 6 decibéis e aumente a voz do diretor musical.” The model is downloaded and cached, so the first real use is ready.
- Local STT: `tools/liverig_stt.py` with faster-whisper tiny transcribed a Windows SAPI test sentence correctly: “Hello LiveRig, set the kick gain to minus six decibels.” The chat PTT capture path was exercised end-to-end (input selection → record → WAV → STT); with a silent test input it correctly reported “STT não reconheceu fala.”

### EverClean stress at minimum latency (64 samples)

- Device: **Soundcraft USB Audio ASIO**, 48 kHz, 32x32, buffer **64**, latency 112/112 samples.
- Test session: the real 22-channel `Soundcraft ui24r` template with its 10 buses, 4 auxes and 10 matrices.
- Safe result: **8 × CALM EverClean**, sustained 60 s: DSP **avg 60.1 %**, **max 88.0 %**, no samples at/above 99.5 %.
- **9 × EverClean** is not safe: 30 s gave DSP **avg 85.8 %**, **max 100 %**, 8 samples at/above 99.5 % (audible dropout risk).
- 10 × EverClean in the isolated stress harness already spikes to 100 %; 10+ is not viable at 64 samples.
- The stress harness with its default 10 plugins per track saturates instantly at 64 samples; use `slots=1` to measure single-instance scaling. Results in `stress/everclean_live_ui24r64*.csv` and `stress/everclean_ui24r64*.csv`.
- Recommendation for a live show with real program material: stay at **6-7 EverClean** to keep headroom for signal-dependent plugin work and OS/UI bursts; **8 is the measured ceiling with noise-floor inputs**.

## Automated checks

- `--control <port>`, optional `tools/liverig_mcp.py`: semantic state/action testing without screenshots. See `docs/AUTOMATION.md`.
- `tools/realworld_mvp_test.py`: hardware/UI/engine MVP suite over the same control socket.
- `cmake --build ... --config Release`: **PASS**.
- `--test-builtins <folder>`: **PASS**, 0 failures. Covered EQ15, GEQ31, Comp, Gate, DeFeedback, Denoise, panels, audio, state round-trip.
- `--test-recorder <folder>`: **PASS**, WAV/FLAC/MP3 takes written and read back, exit code 0.
- `--manual-shots <folder>`: **PASS**, 54 screens rendered without crash.
- `--manual-shots --tablet`: **PASS**, 54 screens rendered at the 9" 1340 x 800 UI scale.
- Alt-click insert removal: **PASS** on desktop and tablet preview (`alt-remove-report.txt`).
- Bus 1 insert check (`--manual-shots` step 34-37): **PASS**, `bus1-report.txt` reports `PASS LiveRig Gate` for both a newly added Bus 1 and a Bus 1 loaded from a session file.
- Startup state: the app reopens the last session used from `last.liverig` and restores its name from `session.txt`; a first run (no snapshot) launches with only the master bus. Verified by loading the ui24r template with `--session` (title showed Soundcraft ui24r).
- Live UI smoke test with the demo session: mixer, filters, aux creation, aux send creation, send modal, rename, master strip.
- Integration checks: Shift selects a mixer range (Ctrl toggles one), group VCA bus-SOF sends move while main gains remain unchanged, and active mute-group state/members round-trip through rig XML (`group-mute-report.txt`: all PASS).

## Tablet notes

- Phone mode and the `--phone` preview were removed; only desktop and Android/touch layouts remain.
- Tablet (9", 1340 x 800): the topmost bar holds the LiveRig mark, Rack/Mixer, every mixer filter (Tracks, Masters, Groups, Aux, Tudo), Views, the dedicated Mute groups button and the gear. The SOF bus row sits under it. The gear menu uses 48 px rows, a 280 px minimum column width and a column break per section, so each section title stays above its items (`41-gear-menu.png`).
- Tablet remote: the panel offers only **Controlar outro aparelho** (no host card, no â€œallowâ€ step) and reports â€œNÃ£o conectadoâ€; the tablet never hosts. Windows always launches exposed for control. Verified with `--tablet --remote-shots` (`remote-1-idle.png`, `remote-3-allowed.png`). The mixer colour ribbon carries the channel name and opens the inserts modal. SOF buttons match strip width, with half-height/half-font touch styling. The inserts modal shows square rack-style stills, six per row, vertically scrolling only (`test-shots/tablet/19-mixer.png`, `39-inserts-modal.png`, `41-gear-menu.png`).
- Portrait is no longer supported or previewed: Android is landscape-only and the `--portrait` option / stacked rack layout were removed.
- The picker offers 55 of the supplied palette colours as a 7-row, 8-column unlabeled swatch grid, every swatch showing a white `Aa`; the eight washed-out pastels marked by the user and the white swatch were removed from the picker. The 64 stored colour indices stay stable so existing sessions keep their colours. Default channel colour is palette blue (#4D9BE6, index 47).

## Aux input quick test

- Created **Aux 1** from Menu â†’ Novo aux.
- Right-clicked track 1's empty insert `+` â†’ Enviar para aux â†’ Aux 1.
- Send card appeared as `Aux 1 / POST -inf dB`.
- Clicking the card opened the send modal with fader, MUTE, POST and level read-out.
- Dragging the fader updated the card to `POST -0.9 dB`.
- Aux return strip appears under the **Aux** filter with fader, mute, pan, OUT patch and inserts.


## Bugs found and fixed

1. **Master channel collision on sessions with more than 8 tracks**
   - The master was pre-created at channel index 8 and was overwritten by track 9 when loading larger sessions.
   - Symptom: rightmost â€œMasterâ€ strip showed the Guitar track/plugins, track 9 and 14 tabs showed `N`, and the real master was missing.
   - Fix: `Engine::loadRig` relocates the master past all session channel indices before loading.
   - Verified in `mixer_masterfix2.png` and `manual/19-mixer.png`: rightmost strip is **Master**, numbers 9 and 14 render correctly.

2. **Tab did not move to the next track while renaming**
   - The inline editorâ€™s Tab handling committed the text but the next editor was closed by the pending focus-lost.
   - Fix: intercept Tab through a `KeyListener`, defer opening the next editor with `MessageManager::callAsync`, and ignore focus-lost while the editor still has focus.
   - Verified in `rename_tab2.png`: Track 2 name editor is open after Tab from Track 1.

3. **Master colour was not persisted**
   - Master colour was missing from the `<MASTER>` save/load and the bus settings sync.
   - Fix: write/read `colour` for the master in sessions and remote bus settings.
   - Verified: double-clicking the Master tab opens **Cor - Master** (`master_color_real.png`).

4. **Fonts too large**
   - SOF bus buttons: `24px` â†’ `18px` (`+` `24px`).
   - Group member cards: `21px` â†’ `14px`.

5. **View editor sizing/font**
   - Cards now match the group binder: mixer insert width/height and the same text size.

6. **Master flicker**
   - Repaint the old and new pinned-master regions when the viewport moves, so the pinned strip is cleared and redrawn correctly while scrolling.
   - A channel repaint now also repaints the pinned master, so moving its pan cannot leave it blank.

7. **Bus SOF visibility**
   - In a bus SOF, all bus masters are now shown except the SOF bus itself; the SOF bus is the pinned last strip.
   - Verified in `sof_bus1.png`.

8. **Pinned master isolation**
   - Removed the vertical separator line.
   - The scrollable strip area is clipped before the pinned master and the gutter is filled with the background, so overflowed channels stop before it instead of showing behind it.
   - Verified in `buses_added2.png` / `sof_bus1.png`.

9. **Bus/master colour**
   - Colour targets now follow the mixer selection: picking a colour applies to every selected channel, including buses, aux returns and the master.
   - Master/bus colours are saved, loaded and remote-synced.

10. **Mixer layout and interaction pass**
    - Every track has a pan slider; buses, aux returns and the master show only their output patch. Track pan is applied in the audio path and saved/synced.
    - The pan slider, PRE/POST and IN/OUT rows fill the strip width; the pan cap matches the slider height. A 4 px gap separates the PRE/POST (or IN/OUT) row from the pan slider, and strips without pan reserve the same gap so every fader stays aligned.
    - The colour picker has no `Sem cor` and no internal colour names.
    - The `Cor >` submenu is gone from the channel right-click menu; `Escolher cor...` opens the grid.
    - Channels always start with a real palette colour (blue, index 47): new tracks, buses, aux returns and the master. Sessions that stored `colour="-1"` load as blue too, so there is no colourless fallback state.
    - Replaced the old 16-colour set with the supplied palette; the picker now shows 55 colours after removing the eight marked pastels and the white swatch.
    - The Main LR SOF button uses the master bus's colour (falling back to the same blue as the master strip), and updates when the master colour changes.
    - Colour names were removed from the palette entirely; they no longer appear in the picker or anywhere else.
    - Active SOF buttons use the channel's own colour; inactive buttons use the same colour at 20% opacity. Main LR follows the master colour like a bus. Verified in `manual/34-mixer-buses.png` (active Main LR red, inactive Bus 1 gold and Bus 2 blue at 20%).
    - Every fader starts and ends at the same height: strips without a pan slider (buses, aux returns, master, groups) reserve the same two control rows as a track, so the fader and meter line up across the mixer. Verified in `manual/38-sof-faders.png` (PRE + pan on tracks, OUT + spacer on buses).
    - Pan sliders and PRE/POST are 24 px high, matching the Mute button.
    - Pan has a center line, quarter ticks, L/R markings and a visible center-to-cap range; pan drag/reset applies across selected tracks.
    - Control-group faders apply their dB delta to the active SOF route: main gain on Main LR, bus send level when a bus is SOF. Verified by integration test (`group-mute-report.txt`).
    - Double-click rename/colour and SOF selection now act on the second press, not on release.
    - Mixer selection works for tracks, buses, aux returns and the master; the insert picker targets the clicked bus/aux strip only. `manual/34-mixer-buses.png` shows Bus 1 selected (blue outline) while Main LR stays active in the SOF bar.
    - Shift-click selects a mixer channel range; Ctrl-click toggles only the clicked channel. Alt-click removes an insert; Alt-drag copies it.
    - SOF buttons match mixer strip width; on touch they retain the reduced height/type and share their row with the gear. A dedicated Mute groups button is in the top bar.
    - Added persistent mute groups with the existing group-member selection workflow. Active mute groups cut all routing for member tracks; member M buttons flash, and the top gear indicates an active group.
    - Verified: `manual/18-mixer-selecao.png`, `manual/34-mixer-buses.png`, `manual/37-bus1-inserted.png`, `manual/38-sof-faders.png`.

11. **Android/touch chrome**
    - The top row has a dedicated Mute groups button; the gear shares the SOF row. The gear menu carries status, Rack/Mixer, filters, Views and session/rig tools.
    - Mixer colour ribbons show the channel name (no more `1`, `B 2`, `M` defaults) and open the inserts modal on tap; the separate name line and insert row are gone, so the fader uses the room.
    - SOF buttons use full mixer-strip width, half height and half font on touch; the SOF row is 36 px high.
    - The inserts modal uses the desktop rack's square still cards, exactly six per row, with vertical scrolling only; tap opens the editor, long-press the insert menu, the dashed `+` adds a plugin.
    - Verified in `test-shots/tablet/19-mixer.png`, `39-inserts-modal.png` and `41-gear-menu.png`.

12. **Mute groups and selected-SOF group faders**
    - Gear/Menu â†’ Grupos de mute â†’ Novo creates a group; group â†’ Editar membros opens a multi-select binder; active state and members are saved in `<MUTEGROUPS>`.
    - The mute-groups dialog is a grid of cards showing the full group names, matching the other binder cards (blue when active); tap toggles a group, long-press/right-click offers Editar membros and Remover, and Novo grupo creates one. See `42b-mute-groups-grid.png`.
    - Template `Soundcraft ui24r.liverig` (in `%APPDATA%\LiveRig Host\Templates` and `resources/templates/`): loads 22 input channels (`INPUT 1`-`INPUT 22`), 10 buses (`BUS 1`-`BUS 10`), 10 matrices (`MTX 1`-`MTX 10`) and 4 FX auxes (`FX 1`-`FX 4`); verified by loading it with `--session` (status showed 22 channels).
- Matrices: new output strips (`Engine::addMatrix`, `MATRIX` rig nodes) receive the Main LR and every bus at -inf with PRE/POST sends, have inserts/gain/mute/out, and are shown under the Masters filter. The top-bar **Matrizes** button opens a card picker (tap = select SOF; long-press/right-click = rename/remove; Nova matriz creates and selects one). The device/filter/SOF workflow is unchanged.
- The load-failure dialog (“Alguns plugins não puderam ser carregados”) now has **Remover plugins não carregados**, which removes every OFFLINE slot across all channels and packs the strips. It is present after both session loading and chain loading.
- Muted members' M buttons blink while the mute group is active. The gear flashes as an active-mute-group indicator.
    - VCA group faders adjust the current SOF destination instead of always changing main gain.
    - `group-mute-report.txt`: **PASS** for bus send movement, main isolation, mute state and member persistence.

13. **Recorder transport layout**
    - Split the transport controls into two rows: REC/STOP on row one, clock/refresh on row two, followed by folder and input controls.
    - Verified in `test-shots/manual/33-gravar.png`; recorder self-test remains PASS.

## Notes / remaining observations

- Opening the old demo/manual session shows an error list because it references analog emulation plugins that were removed from this build. The plugs are correctly marked OFFLINE; the session itself is stale test data, not an app failure.
- Manual screenshots `30-painel-opto.png`, `31-painel-echo.png`, `32-painel-hall.png` also refer to removed emulations and should be removed from the manual generator.
- `assembleRelease` APK (Android arm64, Gradle 8.11 / NDK 28.1): **PASS**, `android/Builds/Android/app/build/outputs/apk/release_/release/app-release_-release.apk`, rebuilt with the new launcher icons (36/48/72/96/144/192 px) and the tablet/touch UI changes.
- Android runtime: not run on a physical 9-inch 1340 x 800 device in this pass; the tablet layout was verified with `--tablet` (same logical size and UI scale).
- Windows context menus no longer include the verbose latency/chain header; compact touch overlays now respect their requested panel width when their content fits.
- Keyboard shortcuts: Ctrl+T adds one channel; Ctrl+N opens the add-items dialog (numeric quantity field accepting integers only + type rows, `+` duplicates a row, remove drops it); Ctrl+Shift+F toggles fine fader mode (Menu → Ferramentas for sensitivity, default 0.7). The old add-multiple-channels dialog and its Ctrl+Shift+T shortcut were removed (use Adicionar itens). The About shortcut list matches; captured in `test-shots/manual/02b-adicionar-itens.png`.
- Selection multi-applies fader/gain, pan, mute, bypass, colour, insert load/replace/remove and chain load. Input/output routing, stereo, send PRE/POST and aux-send edits remain per-channel.

## Screenshots

- Manual: `test-shots/manual/` (now 54 screens; `42`-`44` cover mute-group routing, binder and menu).
- Tablet: `test-shots/tablet/` (54 screens; preview at 9" 1340 x 800).
- All dialogs, one per file: `test-shots/modals/` (33 images, `INDEX.txt` lists each; includes tablet touch-audio and mute-group variants).
- Dialog metrics are unified from the group-member binder (`ModalMetrics` in `Overlay.h`): 16 px labels, 48 px high controls, 6 px gaps. Action buttons are fit-content (`fittedButtonWidth`), so short labels like OK/Concluir no longer sit in oversized boxes. Card grids share one fixed width from the widest card (`fixedCardWidth`), capped so six cards fit per row with no horizontal overflow. Applied to dialog titles, footer buttons, choice grids, binders, views, add-items, audio rows, recorder, remote and Android-sync panels. Re-run `--manual-shots` after the next build to refresh `test-shots/modals/`.
- Bus insert: `test-shots/manual/34-mixer-buses.png`, `35-bus1-menu.png`, `36-bus1-picker.png`, `37-bus1-inserted.png`.
- Master fix: `test-shots/mixer_masterfix2.png`, `test-shots/after_masterfix.png`
- Aux return/send: `test-shots/aux2_created.png`, `test-shots/tudo_with_aux.png`, `test-shots/aux_send_added.png`
- Aux send modal: `test-shots/aux_modal.png`, `test-shots/aux_send_level.png`
- Rename Tab: `test-shots/rename_tab2.png`
- Master colour/menu: `test-shots/master_menu2.png`, `test-shots/master_color5.png`
- Windows insert tabs: clicking a mixer insert opens the Android-style tabbed insert modal focused on that slot; verified with three native inserts (second tab selected, still and plugin screen shown).
- Chat operator behaviour: actionable messages force a tool call on the first round, the prompt forbids questions/confirmations, and `add track <name>` creates and names channels in one command. Factory VST programs are exposed with `plugin programs` / `plugin program`; verified on Waves F6-RTA (23 programs, selected “Kick Kickstart” by name).
- Text fields use `CentredTextEditor`, which recomputes the top indent on every resize so the text line is vertically centred. Applied to search boxes, inline names, IP/address fields, chat config and dialog inputs.
- Insert modal opens at 60% width × 50% height, keeps the tab preview and aux-send tabs, and opens the selected plugin in a separate centred modal above it. That plugin modal follows the plugin's own UI size, including later resizes; native EQ15 was verified. Clicks outside either panel still reach the rack, so another insert pill opens the clicked slot. Creating/removing a send refreshes the tabs.
- Rack channel-head controls were shifted into the vertical centre of the space below the number/name band.
