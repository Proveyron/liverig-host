#!/usr/bin/env python3
"""Local speech-to-text helper for LiveRig Chat.

Open source: faster-whisper (MIT) on CPU. The app invokes this script with a
temporary mono WAV and reads one JSON line from stdout.

  python liverig_stt.py --wav <file.wav> --model small --language pt

The first use downloads the selected Whisper model from Hugging Face. After
that it runs completely offline from the local cache.
"""
import argparse
import json
import sys


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wav", required=True)
    ap.add_argument("--model", default="small")
    ap.add_argument("--language", default="pt-BR")
    ap.add_argument("--beam", type=int, default=1)
    args = ap.parse_args()

    # Whisper uses ISO-639-1 codes, so "pt-BR" maps to "pt". The prompt nudges
    # the model toward Brazilian Portuguese spelling and vocabulary.
    raw_language = (args.language or "").strip().lower().replace("_", "-")
    language = raw_language.split("-", 1)[0] or None
    prompt = "Transcrição em português do Brasil." if language == "pt" else None

    try:
        from faster_whisper import WhisperModel
        model = WhisperModel(args.model, device="cpu", compute_type="int8")
        segments, _ = model.transcribe(
            args.wav,
            language=language,
            initial_prompt=prompt,
            beam_size=max(1, args.beam),
            vad_filter=True,
            without_timestamps=True,
        )
        text = " ".join(seg.text.strip() for seg in segments if seg.text and seg.text.strip())
        print(json.dumps({"ok": True, "text": text.strip()}, ensure_ascii=False), flush=True)
    except Exception as exc:
        print(json.dumps({"ok": False, "error": str(exc)}, ensure_ascii=False), flush=True)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
