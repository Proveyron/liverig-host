"""Lets JUCE host VST3 plugins on Android (used by LiveRig's Android build).

JUCE only enables VST3 hosting on Windows, macOS and Linux. Android has the same dynamic loader
as Linux, so the Linux code path (dlopen, ModuleEntry/ModuleExit, the <arch>-linux folder inside
the .vst3 bundle) works there too. Plugin editors stay off on Android: there is no window system
to embed a plugin's own GUI into, so hosts show generic controls.

usage: python patch_juce_android_vst3.py <JUCE folder>
Safe to run more than once; every change is marked with "LiveRig: Android VST3".
"""
import re
import sys
from pathlib import Path

juce = Path(sys.argv[1]) / "modules"
MARK = "LiveRig: Android VST3"


def patch(rel, edits):
    path = juce / rel
    text = path.read_text(encoding="utf-8")
    if MARK in text:
        print("already patched:", rel)
        return
    for pattern, replacement in edits:
        text, n = re.subn(pattern, replacement, text, count=1, flags=re.M)
        if n != 1:
            raise SystemExit(f"{rel}: no match for {pattern!r}")
    path.write_text(text, encoding="utf-8", newline="")
    print("patched:", rel)


patch("juce_audio_processors_headless/format/juce_PluginFormatDefs.h", [
    (r"^#if JUCE_PLUGINHOST_VST3 && \(JUCE_MAC \|\| JUCE_WINDOWS \|\| JUCE_LINUX \|\| JUCE_BSD\)",
     f"#if JUCE_PLUGINHOST_VST3 && (JUCE_MAC || JUCE_WINDOWS || JUCE_LINUX || JUCE_BSD || JUCE_ANDROID) // {MARK}"),
])

patch("juce_audio_processors_headless/format_types/juce_VST3PluginFormatImpl.h", [
    (r"^#if \(JUCE_LINUX \|\| JUCE_BSD\)(\s*\n\s*#include <sys/utsname.h>)",
     rf"#if (JUCE_LINUX || JUCE_BSD || JUCE_ANDROID) // {MARK}\1"),
    (r"^(\s*)#if JUCE_WINDOWS \|\| JUCE_LINUX \|\| JUCE_BSD(\s*\n\s*library\.close\(\);)",
     r"\1#if JUCE_WINDOWS || JUCE_LINUX || JUCE_BSD || JUCE_ANDROID\2"),
    (r"^(\s*)#if JUCE_WINDOWS \|\| JUCE_LINUX \|\| JUCE_BSD(\s*\n\s*return library\.getFunction)",
     r"\1#if JUCE_WINDOWS || JUCE_LINUX || JUCE_BSD || JUCE_ANDROID\2"),
    (r"^(\s*)#elif JUCE_LINUX \|\| JUCE_BSD(\s*\n\s*static constexpr const char\* entryFnName = \"ModuleEntry\";)",
     r"\1#elif JUCE_LINUX || JUCE_BSD || JUCE_ANDROID\2"),
    (r"^(\s*)#if JUCE_WINDOWS \|\| JUCE_LINUX \|\| JUCE_BSD(\s*\n\s*DynamicLibrary library;)",
     r"\1#if JUCE_WINDOWS || JUCE_LINUX || JUCE_BSD || JUCE_ANDROID\2"),
    (r"(static File getDLLFileFromBundle \(const String& bundlePath\)\s*\n\s*\{\s*\n\s*)#if JUCE_LINUX \|\| JUCE_BSD",
     r"\1#if JUCE_LINUX || JUCE_BSD || JUCE_ANDROID"),
])

patch("juce_audio_processors_headless/format_types/juce_VST3Common.h", [
    (r"(^#elif JUCE_LINUX \|\| JUCE_BSD\s*\n static const Steinberg::FIDString defaultVST3WindowType = Steinberg::kPlatformTypeX11EmbedWindowID;)",
     rf'\1\n#elif JUCE_ANDROID // {MARK}: no plugin editors\n static const Steinberg::FIDString defaultVST3WindowType = "AndroidNoEditor";'),
])

patch("juce_audio_processors/format_types/juce_VST3PluginFormat.cpp", [
    (r"(bool hasEditor\(\) const override\s*\n\s*\{)",
     rf"\1\n       #if JUCE_ANDROID // {MARK}: no window system to embed a plugin's own editor into\n        return false;\n       #endif"),
    (r"(VST3PluginWindow\* createEditor\(\) override\s*\n\s*\{)",
     r"\1\n       #if JUCE_ANDROID\n        return nullptr;\n       #endif"),
])
