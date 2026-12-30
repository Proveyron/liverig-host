#!/usr/bin/env python3
"""Builds catalog.json for the Universal Console Driver Hub.

Reads the vendor INF files that are installed on this machine, so the list of
supported consoles always matches the driver packages actually present.
The driver folders themselves are copied by build_payload.ps1.
"""
from __future__ import annotations

import json
import os
import re
from pathlib import Path

UF = Path(r"C:\Program Files\Fender\Universal Control")
PF = Path(r"C:\Program Files")


def p(*parts: str) -> Path:
    return Path(*parts)


PACKAGES = [
    dict(
        key="behringer-xuf", vendor="Behringer", family="X-UF", series="X32 / legacy USB card",
        src=p(r"C:\Program Files\behringer\UsbAudioDriver_XUF"),
        inf="behringer_xuf_usb.inf", ks="behringer_xuf_usb_avs.inf",
        cp="X-UF USB Control Panel.exe", cp_args="",
        asio=[dict(name="Behringer X-UF USB ASIO x64", guid="{AC62DE1F-71A4-4C03-A420-28DAE8F3B90E}",
                   x64="behringer_xuf_asio_x64.dll", x86="behringer_xuf_asio.dll",
                   x86name="Behringer X-UF USB ASIO", x86guid="{FE348C64-E1C9-46EB-8578-A446A650BD23}")],
        channels="32 x 32", notes="Legacy X32 USB card. Uses Behringer's own control protocol.",
        models=["X32", "X32 Compact", "X32 Producer", "X32 Rack", "X32 Core"],
    ),
    dict(
        key="behringer-xusb", vendor="Behringer", family="X-USB", series="X32 USB card",
        src=p(r"C:\Program Files\behringer\X-USB_Audio_Driver\x64"),
        inf="x-usb_audio.inf", ks="x-usb_audioks.inf",
        cp="XUSBAudioCplApp.exe", cp_args="",
        asio=[dict(name="X-USB ASIO Driver", guid="{C7EF01B0-C3E3-4297-8B16-C9B1D4170C63}",
                   x64="x-usb_audioasio_x64.dll", x86="x-usb_audioasio.dll")],
        channels="32 x 32", notes="The X32 family's 32x32 USB card.",
        models=["X32", "X32 Compact", "X32 Producer", "X32 Rack", "X32 Core"],
    ),
    dict(
        key="behringer-wing", vendor="Behringer", family="WING", series="WING USB card",
        src=p(r"C:\Program Files\behringer\WING-USB_Audio_Driver\x64"),
        inf="wing-usb_audio.inf", ks="wing-usb_audioks.inf",
        cp="WINGUSBAudioCplApp.exe", cp_args="",
        asio=[dict(name="WING-USB ASIO Driver", guid="{773B9AF1-25D4-4647-91AE-4938F8FA25FB}",
                   x64="wing-usb_audioasio_x64.dll", x86="wing-usb_audioasio.dll")],
        channels="48 x 48", notes="48x48 USB card built into every WING.",
        models=["WING", "WING Rack", "WING Compact"],
    ),
    dict(
        key="klark-dn32live", vendor="Klark Teknik", family="DN32-LIVE", series="M32 / DN32-LIVE",
        src=p(r"C:\Program Files\KLARK TEKNIK\DN32-LIVE_Audio_Driver\x64"),
        inf="dn32live_audio.inf", ks="dn32live_audioks.inf",
        cp="DN32LiveAudioCplApp.exe", cp_args="",
        asio=[dict(name="DN32-LIVE ASIO Driver", guid="{C4717BE5-607C-487E-A8EA-F7D41479C8A6}",
                   x64="dn32live_audioasio_x64.dll", x86="dn32live_audioasio.dll")],
        channels="32 x 32", notes="M32 expansion card with USB audio and SD recording.",
        models=["Midas M32", "Midas M32R", "Midas M32C"],
    ),
    dict(
        key="klark-dn32usb", vendor="Klark Teknik", family="DN32-USB", series="M32 / DN32-USB",
        src=p(r"C:\Program Files\KLARK TEKNIK\DN32-USB_Audio_Driver\W10_x64"),
        inf="dn32usb_audio.inf", ks="dn32usb_audioks.inf",
        cp="DN32USBAudioCplApp.exe", cp_args="",
        asio=[dict(name="DN32-USB ASIO Driver", guid="{1230F222-E2DE-4D1A-888A-FD799740B6EE}",
                   x64="dn32usb_audioasio_x64.dll", x86="dn32usb_audioasio.dll")],
        channels="32 x 32", notes="M32 expansion card, 32x32 USB audio.",
        models=["Midas M32", "Midas M32R", "Midas M32C"],
    ),
    dict(
        key="allenheath-sq", vendor="Allen & Heath", family="SQ", series="SQ",
        src=p(r"C:\Program Files\Allen & Heath\SQDriver\W10_x64"),
        inf="SQUSBDriver.inf", ks="SQUSBDriverks.inf",
        cp="SQCPAH.exe", cp_args="",
        asio=[dict(name="SQ ASIO Driver", guid="{C7163526-BE6E-41E8-A9DC-0F01B7397DAF}",
                   x64="SQUSBDriverasio_x64.dll", x86="SQUSBDriverasio.dll")],
        channels="32 x 32 @ 96 kHz", notes="32x32 at the console's own 96 kHz clock.",
        models=["SQ-5", "SQ-6", "SQ-7"],
    ),
    dict(
        key="soundcraft-usb", vendor="Soundcraft", family="USB Audio", series="Ui / Si / Signature",
        src=p(r"C:\Program Files\Harman Pro\Soundcraft\Multi-channel USB Audio"),
        inf="SoundcraftUSBAudio.inf", ks="SoundcraftUSBAudioks.inf",
        cp="SoundcraftUSBCpl.exe", cp_args="",
        asio=[dict(name="Soundcraft USB Audio ASIO", guid="{84CFDE4D-7599-467E-8C1B-294BE70DD7B1}",
                   x64="SoundcraftUSBAudioasio_x64.dll", x86="SoundcraftUSBAudioasio.dll")],
        channels="", notes="Ui24R, Si Impact, Signature MTK and MADI-USB share this package.",
        models=None,
    ),
    dict(
        key="presonus-audiobox", vendor="PreSonus", family="AudioBox", series="AudioBox",
        src=UF / "Drivers" / "AudioBox" / "x64",
        inf="paeusbaudio.inf", ks="paeusbaudioks.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[dict(name="AudioBox ASIO Driver", guid="{AD977C2C-6160-45DA-A6D0-58C3574B5E6A}",
                   x64="paeusbaudioasio_x64.dll", x86="paeusbaudioasio.dll")],
        channels="", notes="Bus-powered AudioBox interfaces; ASIO + WDM.", models=None,
    ),
    dict(
        key="presonus-studio", vendor="PreSonus", family="Studio", series="Studio",
        src=UF / "Drivers" / "StudioUSB" / "x64",
        inf="PaeStudioUsb.inf", ks="PaeStudioUsbks.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[dict(name="Studio USB ASIO Driver", guid="{AA574D50-0956-4E63-9079-9592460984E0}",
                   x64="PaeStudioUsbasio_x64.dll", x86="PaeStudioUsbasio.dll")],
        channels="", notes="Studio 24/26/68/1810/1824 family.", models=None,
    ),
    dict(
        key="presonus-studiolive3", vendor="PreSonus", family="StudioLive Series III", series="StudioLive Series III / SE",
        src=UF / "Drivers" / "StudioLive3" / "x64",
        inf="PaeStudioLive3.inf", ks="PaeStudioLive3ks.inf", winusb="PaeStudioLive3winusb.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[dict(name="StudioLive Series III ASIO", guid="{54EDCF0E-7758-4699-8D92-19042B3F5E70}",
                   x64="PaeStudioLive3asio_x64.dll", x86="PaeStudioLive3asio.dll")],
        channels="", notes="Series III and SE mixers; UC Surface control over USB/Wi-Fi.", models=None,
    ),
    dict(
        key="presonus-studiolivear", vendor="PreSonus", family="StudioLive AR", series="StudioLive AR",
        src=UF / "Drivers" / "StudioLiveAR" / "x64",
        inf="PaeStudioLiveAR.inf", ks="PaeStudioLiveARks.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[dict(name="StudioLive AR ASIO", guid="{D4FBC11F-F215-43B5-8ADD-1EE464CF7074}",
                   x64="PaeStudioLiveARasio_x64.dll", x86="PaeStudioLiveARasio.dll")],
        channels="", notes="Hybrid analog/USB StudioLive AR mixers.", models=None,
    ),
    dict(
        key="presonus-revelator", vendor="PreSonus", family="Revelator", series="Revelator",
        src=UF / "Drivers" / "DSPUSBSeries" / "x64",
        inf="paedspusb.inf", ks="paedspusbks.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[dict(name="Revelator ASIO", guid="{17336E52-66AF-4348-999E-5FC7286C6CED}",
                   x64="PaeDSPUSBasio_x64.dll", x86="PaeDSPUSBasio.dll")],
        channels="", notes="Revelator and Revelator Dynamic USB microphones/interfaces.", models=None,
    ),
    dict(
        key="presonus-studio192", vendor="PreSonus", family="Studio 192", series="Studio 192",
        src=UF / "Drivers" / "Studio192" / "x64",
        inf="PaeStudio192.inf", ks="PaeStudio192ks.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[dict(name="Studio 192 ASIO", guid="{02BCE203-BD53-468E-B37D-8EE730B1806E}",
                   x64="PaeStudio192asio_x64.dll", x86="PaeStudio192asio.dll")],
        channels="", notes="Studio 192 and Studio 192 Mobile.", models=None,
    ),
    dict(
        key="presonus-iostation", vendor="PreSonus", family="ioStation", series="ioStation",
        src=UF / "Drivers" / "ioStation" / "x64",
        inf="Pae_ioStation.inf", ks="Pae_ioStationks.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[dict(name="ioStation ASIO Driver", guid="{B00F6E2B-1C95-46F3-90B0-12CED9524042}",
                   x64="Pae_ioStationasio_x64.dll", x86="Pae_ioStationasio.dll")],
        channels="", notes="ioStation 24c production interface.", models=None,
    ),
    dict(
        key="presonus-studioliveclassic", vendor="PreSonus", family="StudioLive Classic", series="StudioLive Classic",
        src=UF / "Drivers" / "StudioLiveClassic" / "x64",
        inf="PaeSLClassicUSB.inf", ks="PaeSLClassicUSBks.inf", winusb="PaeSLClassicUSBwinusb.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[dict(name="StudioLive Classic USB", guid="{44219045-5008-45BF-B88A-A20A6D8C51F0}",
                   x64="PaeSLClassicUSBasio_x64.dll", x86="PaeSLClassicUSBasio.dll")],
        channels="", notes="StudioLive 16.0.2 USB classic.", models=None,
    ),
    dict(
        key="fender-quantum", vendor="Fender", family="Quantum", series="Quantum",
        src=UF / "Drivers" / "QuantumUSB" / "x64",
        inf="fenderquantumusb.inf", ks="fenderquantumusbks.inf",
        cp=str(UF / "Universal Control.exe"), cp_args="-asio",
        asio=[
            dict(name="Quantum HD ASIO", guid="{347CBBC6-51B7-4575-864A-3D2D2D3BF2E2}",
                 x64="FenderQuantumUSBasio_x64.dll", x86="FenderQuantumUSBasio.dll"),
            dict(name="Quantum ES ASIO", guid="{04213D76-6E4F-4B55-8A3E-56AA4280EFFA}",
                 x64="FenderQuantumUSBasio_x64.dll", x86="FenderQuantumUSBasio.dll"),
        ],
        channels="", notes="Fender Quantum HD/ES interfaces (PreSonus engine).", models=None,
    ),
]

HW_RE = re.compile(r"USB\\VID_([0-9A-Fa-f]{4})&PID_([0-9A-Fa-f]{4})(?:&MI_([0-9A-Fa-f]{2}))?", re.I)
MODEL_RE = re.compile(r'^\s*(?:"([^"]+)"|(%[^%]+%)|([A-Za-z0-9_.]+))\s*=\s*[^,]+\s*,\s*(\S+)\s*$')


def read_inf(path: Path) -> str:
    raw = path.read_bytes()
    if raw.startswith(b"\xff\xfe") or raw.startswith(b"\xfe\xff") or b"\x00" in raw[:400]:
        return raw.decode("utf-16", errors="ignore")
    return raw.decode("utf-8", errors="ignore")


def read_strings(text: str) -> dict[str, str]:
    strings: dict[str, str] = {}
    in_strings = False
    for line in text.splitlines():
        s = line.strip()
        if s.lower().startswith("[strings]"):
            in_strings = True
            continue
        if in_strings and s.startswith("["):
            break
        if in_strings and "=" in s and not s.startswith(";"):
            k, v = s.split("=", 1)
            strings[k.strip().lower()] = v.strip().strip('"')
    return strings


def parse_models(inf: Path, strings: dict[str, str]) -> list[dict]:
    text = read_inf(inf)
    out: list[dict] = []
    seen: set[tuple[str, str, str]] = set()
    for line in text.splitlines():
        s = line.strip()
        if s.startswith(";") or s.startswith("[") or "=" not in s:
            continue
        if not HW_RE.search(s):
            continue
        m = MODEL_RE.match(line)
        if not m:
            continue
        name = (m.group(1) or m.group(2) or m.group(3) or "").strip()
        if name.startswith("%") and name.endswith("%"):
            name = strings.get(name.strip("%").lower(), name)
        hwid = HW_RE.search(m.group(4))
        if not name or not hwid:
            continue
        key = (name, hwid.group(1).upper(), hwid.group(2).upper())
        if key in seen:
            continue
        seen.add(key)
        out.append(dict(model=name, vid=hwid.group(1).upper(), pid=hwid.group(2).upper(), mi=(hwid.group(3) or "").upper()))
    return out


def clean_model_name(name: str) -> str:
    name = re.sub(r"\s*\((unsupported mode|MIDI|CTRL|UCNET)\)\s*$", "", name, flags=re.I)
    name = re.sub(r"\s+MIDI\s*$", "", name, flags=re.I)
    name = name.replace("BEHRINGER ", "").replace("KLARK TEKNIK ", "").replace("Soundcraft ", "")
    return name.strip()


def main() -> None:
    packages: list[dict] = []
    consoles: list[dict] = []
    merged: dict[tuple[str, str, str], dict] = {}

    for spec in PACKAGES:
        src: Path = spec["src"]
        inf = src / spec["inf"]
        if not inf.exists():
            print(f"skip {spec['key']}: missing {inf}")
            continue
        strings = read_strings(read_inf(inf))
        parsed = parse_models(inf, strings)

        models = spec.get("models")
        rows: list[dict] = []
        if models:
            # A card/driver that covers a console family: one row per console, same USB ID.
            vids = sorted({(r["vid"], r["pid"]) for r in parsed}) or [("0000", "0000")]
            for i, model in enumerate(models):
                vid, pid = vids[min(i, len(vids) - 1)]
                rows.append(dict(model=model, vid=vid, pid=pid, mi=""))
        else:
            rows = parsed

        for row in rows:
            name = clean_model_name(row["model"])
            if not name:
                continue
            ident = (spec["vendor"], spec["series"], name)
            entry = merged.get(ident)
            if entry is None:
                entry = dict(
                    id=f"{spec['key']}-{len(merged)}",
                    vendor=spec["vendor"], series=spec["series"], model=name,
                    package=spec["key"], ids=[],
                    channels=spec.get("channels", ""), notes=spec.get("notes", ""),
                )
                merged[ident] = entry
                consoles.append(entry)
            hwid = dict(vid=row["vid"], pid=row["pid"])
            if hwid not in entry["ids"]:
                entry["ids"].append(hwid)

        packages.append(dict(
            key=spec["key"], vendor=spec["vendor"], family=spec["family"], series=spec["series"],
            inf=spec["inf"], ks=spec.get("ks", ""), winusb=spec.get("winusb", ""),
            provider=spec["vendor"], cp=spec.get("cp", ""), cpArgs=spec.get("cp_args", ""),
            asio=spec.get("asio", []), channels=spec.get("channels", ""),
            notes=spec.get("notes", ""), source=str(src),
            consoleCount=0,
        ))

    for entry in consoles:
        entry["vid"] = entry["ids"][0]["vid"]
        entry["pid"] = entry["ids"][0]["pid"]
    consoles.sort(key=lambda e: (e["vendor"].lower(), e["series"].lower(), e["model"].lower()))
    for pkg in packages:
        pkg["consoleCount"] = sum(1 for c in consoles if c["package"] == pkg["key"])

    out = dict(
        version=3,
        generated="2026-11-24",
        packages=packages,
        consoles=consoles,
    )
    dest = Path(__file__).resolve().parent.parent / "catalog.json"
    dest.write_text(json.dumps(out, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"wrote {dest}: {len(packages)} packages, {len(consoles)} consoles")


if __name__ == "__main__":
    main()
