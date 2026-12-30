# LiveRig automation layer

The app can expose a loopback-only JSON control socket for automated tests and LLM/MCP agents.
It is opt-in: without `--control`, no socket is opened.

The point is to verify behaviour from **semantic state** instead of taking screenshots all the time:
query channels, sends, selection, open dialogs, audio device and session; perform actions; then
query again.

## Start

```powershell
# isolated data folder, does not touch your own rig:
powershell -File tools/liverig_agent.ps1 -Exe "C:\path\to\LiveRig Host.exe" -Port 8093

# optional: open a session and/or the tablet UI:
powershell -File tools/liverig_agent.ps1 -Exe "...\LiveRig Host.exe" -Session "C:\...\Soundcraft ui24r.liverig" -Tablet
```

Or launch directly:

```powershell
$env:LIVERIG_DATA = "$env:TEMP\liverig-agent-data"
& "C:\...\LiveRig Host.exe" --control 8093
```

`--control` implies no autosave of `last.liverig`, so a test run cannot overwrite the user's
last session. Use the explicit `save_rig` action when a test needs a file.

## Raw protocol

One request per TCP connection. A request is one JSON line; the response is one JSON line.
Bind address is always `127.0.0.1`.

```json
{"id":1,"method":"state"}
{"id":2,"method":"action","action":"set_gain","params":{"channel":0,"db":-6}}
{"id":3,"method":"action","action":"select","params":{"channel":3,"mode":"add"}}
{"id":4,"method":"action","action":"screenshot","params":{"path":"C:\\temp\\rig.png"}}
```

`state` returns the full semantic state: session, window, audio device, overlays, SOF, selected
channels, and every used channel with gain/pan/mute/PAFL/I/O, inserts, bus/aux/matrix sends,
groups, mute groups and views. Each channel also carries `peakInDb` and `peakOutDb`; they show the
most recent block peaks since the mixer's meter tick, so poll `state` while audio is running to
verify real input level. The top-level `dspPct` is the audio device's current callback load.

`action` returns `{"ok":true}` or `{"ok":false,"error":"..."}`. Query `state` again for results.

## Actions

| Action | Params |
|---|---|
| `audio_devices` | – returns current device and every type's input/output names |
| `set_audio_device` | `type`, optional `input`, `output`, `rate`, `buffer` |
| `ui24_connect` / `ui24_disconnect` | `ip` (connect), – (disconnect) |
| `ui24_state` | – connected, IP, status, physical inputs and known gains |
| `ui24_set_gain` | `input` 1..22 and integer `db`, or `channel` and integer `db` for a mapped channel |
| `ui24_show` / `ui24_gain_dialog` | open console panel / physical-gain dialog for `channel` |
| `gain_mode` | `on`; the mixer faders control UI24R preamp gain |
| `ui24_raw` | `text`; diagnostics, sends one raw console message |
| `console_profile` | `index`; opens the catalogue profile (Ui24 opens the live console panel) |
| `chat_show` / `chat_send` | opens the chat, or sends `text` through the open chat panel |
| `chat_ptt_start` / `chat_ptt_stop` | automation/test entries for push-to-talk capture (the UI button latches: click starts, click again stops) |
| `read` | `what` (`overview`, `channels`, `channel`, `groups`, `mute`, `console`, `overlays`, `profiles`, `recorder`, `plugins`/`vsts`), optional `target`, `limit`; compact LLM-safe read |
| `cmd` | `script`; compact batched command language (`help` returns the grammar) |
| `plugin_params` / `plugin_set_param` | native/VST insert parameter list (optional `filter`/`limit`) and set by 1-based index or name (display text or `@normalized`) |
| `plugin_programs` / `plugin_set_program` | list/select factory VST programs by 1-based index or exact/partial name |
| `plugin_presets` / `load_preset` | list saved `.lrpreset` files for the slot's plugin and load one by name or path |
| `recorder_start` | `folder`, `inputs` array, optional `names`, `format` (`wav`/`flac`/`mp3`), `mp3Kbps` |
| `recorder_stop` | – |
| `recorder_status` | – |
| `select` | `channel`, `mode` = `replace` / `add` / `range` / `none` |
| `set_gain` | `channel`, `db` (uses the current SOF/fader semantics) |
| `set_pan` | `channel`, `pan` (-1..1) |
| `set_mute` | `channel`, `on` |
| `set_pafl` | `channel`, `on` |
| `clear_pafl` | – |
| `set_slot` | `channel`, `slot`, optional `bypass`, `mix`, `sidechain`, `preset` |
| `add_group` / `add_mute_group` | – |
| `group_member` / `mute_group_member` | `group`, `channel` (toggles membership) |
| `set_group_db` | `group`, `db` |
| `mute_group_active` | `group`, `on` |
| `set_send` | `channel`, `bus`, `db`, optional `pre` |
| `set_aux_send` | `channel`, `aux`, `db`, optional `pre`, `mute`, `on` |
| `set_matrix_send` | `channel`, `matrix`, `db`, optional `pre` |
| `set_sof` | `bus` = -1 for Main, or `matrix` = slot |
| `show_mixer` | `on` |
| `add` | `kind` = `track` / `bus` / `aux` / `matrix` |
| `remove` | `channel` (track, bus or matrix; aux removal is not supported) |
| `rename` | `channel`, `name` |
| `colour` / `color` | `channel`, palette `colour` index |
| `set_io` | `channel`, `inL`, `inR`, `outL`, `outR` |
| `load_plugin` | `channel`, `slot`, `name` (exact known plugin name or file id) |
| `remove_plugin` | `channel`, `slot` |
| `move_plugin` | `fromChannel`, `fromSlot`, `toChannel`, `toSlot` |
| `open_inserts` | `channel`, optional `slot` |
| `close_overlays` | – |
| `screenshot` | optional `path`, `x`, `y`, `w`, `h` |
| `save_rig` | `path` |
| `load_session` | `path` |
| `quit` | – |

## MCP bridge

`tools/liverig_mcp.py` is a dependency-free MCP stdio server exposing:

- `liverig_state`
- `liverig_action`
- `liverig_batch` (several actions, optional final state)
- `liverig_screenshot` (last resort)
- `liverig_wait`

Start the app with `--control 8093`, then add this to your MCP client configuration (OpenCode example):

```json
{
  "mcp": {
    "liverig": {
      "type": "local",
      "command": ["python", "tools/liverig_mcp.py", "--port", "8093"],
      "enabled": true
    }
  }
}
```

Adjust the script path if the MCP client does not run from the repository root.

## Typical agent loop

1. `liverig_state` — see current session and channels.
2. `liverig_batch` — add a track, set gain/mute/pan, select it.
3. `liverig_state` — assert the values.
4. `liverig_action` `open_inserts` / `load_plugin` / `remove_plugin` and state again.
5. Only take a screenshot when a layout question cannot be answered from state.

This keeps verification fast, avoids image tokens, and makes regressions machine-checkable.
