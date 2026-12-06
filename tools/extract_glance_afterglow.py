#!/usr/bin/env python3
"""Extract the approved Afterglow ringtone phrase as little-endian PCM."""
import argparse
from hashlib import sha256
from pathlib import Path
import wave

ROOT = Path(__file__).resolve().parents[1]
PREVIEW = ROOT / 'build/audio-preview/incoming-call-afterglow-preview.wav'
OUTPUT = ROOT / 'assets/music/glance_afterglow.pcm'
RATE = 16000
PHRASE_FRAMES = RATE * 1755 // 1000  # Remaining time in the 2650 ms cycle is silence.
# Verify the approved phrase in CI without committing the WAV preview.
APPROVED_SHA256 = 'b75c4d590e6ab0b132a1487f4df395e5c116300c850adb9f03b9ea00bab34f4a'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check', action='store_true', help='verify the embedded PCM without reading the preview')
    args = parser.parse_args()
    if args.check:
        pcm = OUTPUT.read_bytes()
    else:
        with wave.open(str(PREVIEW), 'rb') as preview:
            if (preview.getnchannels(), preview.getsampwidth(), preview.getframerate(), preview.getcomptype()) != (1, 2, RATE, 'NONE'):
                raise ValueError('Expected 16 kHz mono 16-bit PCM')
            pcm = preview.readframes(PHRASE_FRAMES)
    if len(pcm) != PHRASE_FRAMES * 2 or sha256(pcm).hexdigest() != APPROVED_SHA256:
        raise ValueError('PCM does not match the approved Afterglow phrase')
    if not args.check:
        OUTPUT.parent.mkdir(parents=True, exist_ok=True)
        OUTPUT.write_bytes(pcm)
    print(f'Afterglow ringtone: PASS ({len(pcm)} bytes; exact approved first phrase)')


if __name__ == '__main__':
    main()
