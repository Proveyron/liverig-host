"""Build a demo LiveRig session (a typical live input list) from the scanned plugin list.

usage: python make_demo_session.py <plugins.xml> <out.liverig>
Plugins missing from plugins.xml are skipped.
"""
import sys
import xml.etree.ElementTree as ET

RED, ORANGE, AMBER, YELLOW, GREEN, TEAL, BLUE, VIOLET, PURPLE, PINK, GREY = 0, 1, 2, 3, 5, 6, 9, 11, 12, 14, 15

# name, colour, stereo, dual out, inL, inR, outL, outR, plugins
TRACKS = [
    ("Kick In", RED, False, False, 0, -1, 0, -1, ["SSLGChannel Mono", "Smack Attack Mono", "PuigTec EQP1A Mono"]),
    ("Kick Out", RED, False, False, 1, -1, 1, -1, ["dbx-160 Mono", "REQ 6 Mono"]),
    ("Snare Top", ORANGE, False, False, 2, -1, 2, -1, ["LiveRig Gate", "SSLChannel Mono", "CLA-76 Mono", "Smack Attack Mono"]),
    ("Snare Bottom", ORANGE, False, False, 3, -1, 3, -1, ["LR British 73", "C6 Mono"]),
    ("Hi-Hat", AMBER, False, False, 4, -1, 4, -1, ["F6 Mono", "LR Passive EQ 1A"]),
    ("Tom 1", YELLOW, False, False, 5, -1, 5, -1, ["UADx dbx 160 Compressor", "SSLEQ Mono"]),
    ("Overheads", YELLOW, True, False, 6, 7, 6, 7, ["LiveRig EQ7", "SSLChannel Stereo", "PuigTec MEQ5 Stereo"]),
    ("Bass DI", GREEN, False, False, 8, -1, 8, -1, ["RBass Mono", "LiveRig Comp", "CLA-3A Mono", "UADx 1176 FET Compressor"]),
    ("Guitar", TEAL, False, False, 9, -1, 9, -1, ["LR Tube Pre", "LR Space Tape Echo", "F6 Mono"]),
    ("Keys", BLUE, True, False, 10, 11, 10, 11, ["LR Hall 480", "L2 Stereo"]),
    ("Lead Vocal", VIOLET, False, True, 12, -1, 12, 13,
     ["SSLChannel Mono", "RDeEsser Mono", "CLA-2A Mono", "UADx LA-2A Tube Compressor", "C6 Mono",
      "H-Delay Mono/Stereo", "MannyM Reverb Mono/Stereo"]),
    ("Backing Vox", PURPLE, False, False, 13, -1, 14, -1, ["LR Opto Leveler", "LR De-Ess 902", "LR Plate 140"]),
    ("Speech Mic", PINK, False, False, 14, -1, 15, -1, ["LR Console E", "LR FET 76"]),
    ("Playback", GREY, True, False, 15, 16, 16, 17, ["LiveRig GEQ31", "L1 limiter Stereo", "WLM Meter Stereo"]),
]

known = {p.get("name"): p for p in ET.parse(sys.argv[1]).getroot().iter("PLUGIN")}
# LiveRig's built-in plugins aren't in plugins.xml (the app adds them itself)
BUILTIN = (("LiveRig EQ7", "EQ7", "EQ"), ("LiveRig GEQ31", "GEQ31", "EQ"), ("LiveRig Comp", "Comp", "Dynamics"), ("LiveRig Gate", "Gate", "Dynamics"),
           ("LR British 73", "British73", "Fx|EQ"), ("LR Passive EQ 1A", "PassiveEq1A", "Fx|EQ"), ("LR Tube Pre", "TubePre", "Fx|Distortion"),
           ("LR Space Tape Echo", "SpaceEcho", "Fx|Delay"), ("LR Opto Leveler", "OptoLeveler", "Fx|Dynamics"), ("LR De-Ess 902", "DeEss902", "Fx|Dynamics"),
           ("LR Plate 140", "Plate140", "Fx|Reverb"), ("LR Console E", "ConsoleE", "Fx|EQ"), ("LR FET 76", "Fet76", "Fx|Dynamics"),
           ("LR Hall 480", "Hall480", "Fx|Reverb"))
for name, ident, cat in BUILTIN:
    known[name] = ET.Element("PLUGIN", name=name, descriptiveName=name, format="LiveRig", category=cat, manufacturer="LiveRig",
                             version="1.1.0", file="LiveRig:" + ident, uniqueId="0", isInstrument="0", numInputs="2", numOutputs="2",
                             isShell="0", hasARAExtension="0", uid="0")
# per-insert extras: (track, plugin) -> SLOT attributes
EXTRA = {("Snare Top", "LiveRig Gate"): {"sidechain": "3"}, ("Bass DI", "LiveRig Comp"): {"mix": "0.6"}}
rig = ET.Element("LIVERIG", version="2", visibleChannels=str(len(TRACKS)))
for i, (name, colour, stereo, dual, il, ir, ol, orr, plugins) in enumerate(TRACKS):
    ch = ET.SubElement(rig, "CHANNEL", index=str(i), row=str(i), name=name, colour=str(colour),
                       stereo=str(int(stereo)), dualOut=str(int(dual)), inL=str(il), inR=str(ir),
                       outL=str(ol), outR=str(orr), gain="1.0", mute="0")
    for s, p in enumerate(plugins):
        if p not in known:
            print("missing:", p)
            continue
        slot = ET.SubElement(ch, "SLOT", index=str(s), bypass="0", preset="", **EXTRA.get((name, p), {}))
        slot.append(known[p])
ET.ElementTree(rig).write(sys.argv[2], encoding="utf-8", xml_declaration=True)
print("tracks:", len(TRACKS))
