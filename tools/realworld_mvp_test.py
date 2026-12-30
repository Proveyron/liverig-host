#!/usr/bin/env python3
"""Real-world MVP smoke suite for LiveRig Host over --control.

Run the app first (prefer tools/liverig_agent.ps1 with an isolated data folder):

  python tools/realworld_mvp_test.py --port 8093 --device "Soundcraft USB Audio ASIO"

Checks device streaming, the UI24R 22-input patch (physical 1 -> In 11), faders,
mute/pan/PAFL, inserts, sends, groups, mute groups, session save/load, UI state,
optional screenshot and a 22-track recording take.
"""
import argparse
import glob
import json
import os
import socket
import sys
import time

class Client:
    def __init__(self, port, host="127.0.0.1"):
        self.port, self.host, self.seq = port, host, 0

    def call(self, request, timeout=60):
        self.seq += 1
        request.setdefault("id", self.seq)
        with socket.create_connection((self.host, self.port), timeout=timeout) as s:
            s.sendall((json.dumps(request) + "\n").encode("utf-8"))
            data = b""
            while b"\n" not in data:
                chunk = s.recv(65536)
                if not chunk:
                    break
                data += chunk
        reply = json.loads(data.split(b"\n", 1)[0].decode("utf-8"))
        if "error" in reply and not isinstance(reply.get("result"), dict):
            raise RuntimeError(json.dumps(reply["error"]))
        return reply.get("result", reply)

    def state(self, timeout=60):
        return self.call({"method": "state"}, timeout)

    def action(self, action, **params):
        return self.call({"method": "action", "action": action, "params": params})


class Suite:
    def __init__(self, client, args):
        self.c, self.args = client, args
        self.failures = []
        self.checks = 0

    def check(self, ok, what, detail=""):
        self.checks += 1
        print(("  PASS  " if ok else "  FAIL  ") + what + (("  [" + str(detail) + "]") if detail else ""))
        if not ok:
            self.failures.append(what + (("  [" + str(detail) + "]") if detail else ""))

    def ok(self, result, what):
        self.check(isinstance(result, dict) and result.get("ok") is True, what, result)
        return isinstance(result, dict) and result.get("ok") is True

    def run(self):
        c = self.c
        st = c.state()
        print("Session:", st.get("sessionName") or "(untitled)")
        print("Audio:", st.get("audio", {}).get("device"), st.get("audio", {}).get("rate"),
              "Hz,", st.get("audio", {}).get("block"), "smp")

        if self.args.device:
            r = c.action("set_audio_device", type=self.args.type, input=self.args.device,
                         output=self.args.device, rate=48000, buffer=self.args.buffer)
            self.check(r.get("ok") is True, "audio device selected: " + self.args.device, r)
            time.sleep(1)
            st = c.state()

        audio = st.get("audio", {})
        if self.args.require_device:
            self.check(self.args.device.lower() in (audio.get("device") or "").lower(),
                       "UI24R ASIO device is current", audio.get("device"))
        self.check(audio.get("inputs", 0) >= 32, "device exposes at least 32 inputs", audio.get("inputs"))
        self.check(audio.get("outputs", 0) >= 32, "device exposes at least 32 outputs", audio.get("outputs"))
        self.check(st.get("status", "").find("22 canais") >= 0 or "22 canais" in st.get("status", ""),
                   "22 input channels active", st.get("status"))

        tracks = [ch for ch in st["channels"] if ch["kind"] == "track"]
        self.check(len(tracks) == 22, "22 track strips present", len(tracks))
        self.check([ch["inL"] for ch in tracks] == list(range(10, 32)),
                   "physical inputs 1..22 patched to In 11..32 (0-based 10..31)",
                   [ch["inL"] for ch in tracks])
        self.check(all(ch["inR"] == -1 for ch in tracks), "22 input tracks are mono (no right input)")

        # make sure the fader tests address channel gain, not a bus send
        c.action("set_sof", bus=-1, matrix=-1)

        # fader, mute, pan, PAFL
        ch0 = tracks[0]["index"]
        self.ok(c.action("set_gain", channel=ch0, db=-6.0), "set channel 1 gain to -6 dB")
        st = c.state()
        g = [x for x in st["channels"] if x["index"] == ch0][0]["gainDb"]
        self.check(abs(g + 6.0) < 0.05, "gain read back", g)
        self.ok(c.action("set_pan", channel=ch0, pan=-0.5), "set pan -0.5")
        st = c.state()
        self.check(abs([x for x in st["channels"] if x["index"] == ch0][0]["pan"] + 0.5) < 1e-4,
                   "pan read back")
        self.ok(c.action("set_mute", channel=ch0, on=True), "mute channel 1")
        st = c.state()
        self.check([x for x in st["channels"] if x["index"] == ch0][0]["mute"] is True, "mute read back")
        self.ok(c.action("set_mute", channel=ch0, on=False), "unmute channel 1")
        self.ok(c.action("set_pafl", channel=ch0, on=True), "PAFL channel 1")
        st = c.state()
        self.check([x for x in st["channels"] if x["index"] == ch0][0]["pafl"] is True, "PAFL read back")
        self.ok(c.action("clear_pafl"), "clear PAFL")

        # inserts: load, bypass, mix, remove
        self.ok(c.action("load_plugin", channel=ch0, slot=0, name="LiveRig EQ7"), "load LiveRig EQ7")
        st = c.state()
        slots = [x for x in st["channels"] if x["index"] == ch0][0]["slots"]
        self.check(slots and slots[0]["loaded"] and slots[0]["name"] == "LiveRig EQ7", "insert 1 loaded")
        self.ok(c.action("set_slot", channel=ch0, slot=0, bypass=True, mix=0.5), "set insert bypass + 50% mix")
        st = c.state()
        slots = [x for x in st["channels"] if x["index"] == ch0][0]["slots"]
        self.check(slots[0]["bypass"] is True and abs(slots[0]["mix"] - 0.5) < 1e-4,
                   "insert bypass/mix read back")
        self.ok(c.action("remove_plugin", channel=ch0, slot=0), "remove insert 1")

        # bus send / aux send / matrix send
        if st.get("buses"):
            bus = st["buses"][0]["slot"]
            self.ok(c.action("set_send", channel=ch0, bus=bus, db=-6.0, pre=False), "set bus 1 send -6 dB")
            st = c.state()
            s = [x for x in st["channels"] if x["index"] == ch0][0]["sends"][bus]
            self.check(abs(s["db"] + 6.0) < 0.1 and s["pre"] is False, "bus send read back", s)
        if st.get("auxes"):
            aux = st["auxes"][0]["slot"]
            self.ok(c.action("set_aux_send", channel=ch0, aux=aux, db=-9.0, pre=True), "set aux 1 send -9 dB")
            st = c.state()
            a = [x for x in st["channels"] if x["index"] == ch0][0]["auxSends"][aux]
            self.check(abs(a["db"] + 9.0) < 0.1 and a["pre"] is True and a["on"] is True,
                       "aux send read back", a)
        if st.get("matrices"):
            m = st["matrices"][0]["slot"]
            self.ok(c.action("set_matrix_send", channel=ch0, matrix=m, db=-12.0, pre=False),
                    "set matrix 1 send -12 dB")
            st = c.state()
            mm = [x for x in st["channels"] if x["index"] == ch0][0]["matrixSends"][m]
            self.check(abs(mm["db"] + 12.0) < 0.1, "matrix send read back", mm)

        # groups / mute groups
        r = c.action("add_group")
        self.check(r.get("ok") is True, "add control group", r)
        gidx = r.get("group", -1)
        if gidx >= 0:
            self.ok(c.action("group_member", group=gidx, channel=ch0), "add channel 1 to group")
            self.ok(c.action("set_group_db", group=gidx, db=-3.0), "set group lever -3 dB")
            st = c.state()
            grp = [x for x in st["groups"] if x["index"] == gidx][0]
            self.check(ch0 in grp["members"] and abs(grp["db"] + 3.0) < 0.1, "group read back", grp)
        r = c.action("add_mute_group")
        self.check(r.get("ok") is True, "add mute group", r)
        midx = r.get("group", -1)
        if midx >= 0:
            self.ok(c.action("mute_group_member", group=midx, channel=ch0), "add channel 1 to mute group")
            self.ok(c.action("mute_group_active", group=midx, on=True), "activate mute group")
            st = c.state()
            mg = [x for x in st["muteGroups"] if x["index"] == midx][0]
            self.check(mg["active"] is True and ch0 in mg["members"], "mute group read back", mg)
            self.ok(c.action("mute_group_active", group=midx, on=False), "deactivate mute group")

        # SOF and a UI overlay
        self.ok(c.action("set_sof", bus=0), "switch SOF to Bus 1")
        st = c.state()
        self.check(st.get("sofBus") == 0, "SOF bus read back")
        self.ok(c.action("set_sof", bus=-1), "switch SOF back to Main")
        self.ok(c.action("open_inserts", channel=ch0), "open insert screen")
        st = c.state()
        self.check(any("Inserts" in o.get("title", "") for o in st.get("overlays", [])), "insert overlay visible",
                   st.get("overlays"))
        self.ok(c.action("close_overlays"), "close overlays")

        # session save / load
        base = os.path.join(self.args.work, "mvp-session.liverig")
        self.ok(c.action("save_rig", path=base), "save session")
        self.check(os.path.exists(base) and os.path.getsize(base) > 1000, "session file written",
                   os.path.getsize(base) if os.path.exists(base) else -1)
        self.ok(c.action("load_session", path=base), "load saved session")
        st2 = c.state()
        self.check([x["inL"] for x in st2["channels"] if x["kind"] == "track"] == list(range(10, 32)),
                   "patch survives session round-trip")

        # real multitrack recording from the 22 physical inputs
        take_root = os.path.join(self.args.work, "takes")
        os.makedirs(take_root, exist_ok=True)
        names = [("INPUT %d" % (i + 1)) for i in range(22)]
        r = c.action("recorder_start", folder=take_root, inputs=list(range(10, 32)), names=names,
                     format="wav")
        self.check(r.get("ok") is True, "start 22-track WAV recording", r)
        time.sleep(self.args.record_seconds)
        st = c.state()
        self.check(st.get("recording") is True, "recorder reports recording")
        rs = c.action("recorder_status")
        folder = rs.get("folder", "")
        samples = rs.get("samples", 0)
        dropped = rs.get("droppedBlocks", 1)
        self.ok(c.action("recorder_stop"), "stop recording")
        time.sleep(0.8)
        rs2 = c.action("recorder_status")
        self.check(rs2.get("recording") is False, "recorder stopped", rs2)
        self.check(dropped == 0, "no dropped recording blocks", dropped)
        wavs = glob.glob(os.path.join(folder, "*.wav")) if folder else []
        self.check(len(wavs) == 22, "22 WAV files written", len(wavs))
        lengths = []
        for f in wavs:
            try:
                import wave
                with wave.open(f, "rb") as w:
                    lengths.append(w.getnframes())
                    self.check(w.getnchannels() == 1 and w.getsampwidth() == 3,
                               "WAV is mono 24-bit: " + os.path.basename(f))
            except Exception as exc:
                self.check(False, "WAV readable: " + os.path.basename(f), exc)
        self.check(samples > 0 and lengths and min(lengths) > 0, "WAV files non-empty",
                   (samples, lengths[:2]))
        if lengths:
            self.check(max(lengths) - min(lengths) <= 256 and abs(lengths[0] / 48000.0 - self.args.record_seconds) < 0.5,
                       "22 tracks have the same expected duration",
                       (min(lengths), max(lengths)))

        # add / remove a track, bus and matrix
        n0 = len([x for x in c.state()["channels"] if x["kind"] == "track"])
        r = c.action("add", kind="track")
        self.check(r.get("ok") is True, "add track", r)
        if r.get("channel", -1) >= 0:
            self.ok(c.action("remove", channel=r["channel"]), "remove added track")
        r = c.action("add", kind="bus")
        self.check(r.get("ok") is True, "add bus", r)
        if r.get("channel", -1) >= 0:
            self.ok(c.action("remove", channel=r["channel"]), "remove added bus")
        r = c.action("add", kind="matrix")
        self.check(r.get("ok") is True, "add matrix", r)
        if r.get("channel", -1) >= 0:
            self.ok(c.action("remove", channel=r["channel"]), "remove added matrix")

        # screenshot is optional, but it must work
        if self.args.screenshot:
            r = c.action("screenshot", path=self.args.screenshot, w=1000, h=650)
            self.check(r.get("ok") is True and os.path.exists(self.args.screenshot),
                       "screenshot action", self.args.screenshot)

        # report live input levels; no source is not a failure
        st = c.state()
        peaks = [(x["name"], x["peakInDb"]) for x in st["channels"] if x["kind"] == "track"]
        loudest = max((p[1] for p in peaks), default=-100)
        print("  INFO  loudest live input now: %.1f dB" % loudest)

        print("\n%d checks, %d failure(s)" % (self.checks, len(self.failures)))
        for f in self.failures:
            print("  FAILED:", f)
        return 0 if not self.failures else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8093)
    ap.add_argument("--type", default="ASIO")
    ap.add_argument("--device", default="Soundcraft USB Audio ASIO")
    ap.add_argument("--buffer", type=int, default=256)
    ap.add_argument("--require-device", action="store_true")
    ap.add_argument("--work", default=os.path.join(os.environ.get("TEMP", "."), "liverig-mvp"))
    ap.add_argument("--record-seconds", type=float, default=2.0)
    ap.add_argument("--screenshot", default="")
    args = ap.parse_args()
    os.makedirs(args.work, exist_ok=True)
    try:
        return Suite(Client(args.port), args).run()
    except Exception as exc:
        print("FATAL:", exc)
        return 2


if __name__ == "__main__":
    sys.exit(main())
