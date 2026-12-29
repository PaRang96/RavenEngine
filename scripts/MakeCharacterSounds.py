"""Writes the Characters scene's sounds (docs/CharactersDesign.md, CH3): footsteps, a sword's swing and
its hit, synthesized, with their sound events. The same files on every run.

    python scripts/MakeCharacterSounds.py
"""

import math
import random
import struct
import wave
from pathlib import Path

CONTENT = Path(__file__).resolve().parent.parent / "Games/Samples/Content"
RATE = 48000

# File format: never change an ID.
CLIPS = {
    "Step1": "0b9f5c1e-7c0d-4f6a-9a53-3f0f6b8f2a11",
    "Step2": "5a7d2c84-19e6-4b0b-8f4e-c2d1b3a96e27",
    "Hit": "29dea9bd-247e-4c66-8280-4ebcc9544606",
    "Swing": "c81e64f0-52ab-4d39-b7c5-6e9a0d4f7b38",
}
EVENTS = {
    "Hit": ("069198e1-778d-48d3-a290-06badfc4e67d", ["Hit"],
            "volume 0.5 0.65\npitch 0.9 1.1\nbus Effects\nlimit Hit 4 stop-oldest\nspatial 3 40\n"),
    "Step": ("e2b7a9d6-3c41-4e58-a0f7-91c5d8b6f249", ["Step1", "Step2"],
             "volume 0.35 0.5\npitch 0.92 1.08\nbus Effects\npriority 0.5\nlimit Step 8 stop-oldest\nspatial 3 30\n"),
    "Swing": ("74d3f1b8-a65e-4c92-8b1d-0f7e2c9a635a", ["Swing"],
              "volume 0.6 0.75\npitch 0.94 1.06\nbus Effects\nlimit Swing 4 stop-oldest\nspatial 3 40\n"),
}


def write_text(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(text.encode())


def write_clip(name, seconds, sample, peak):
    noise = random.Random(name)
    values = [sample(index / RATE, noise.uniform(-1, 1)) for index in range(int(seconds * RATE))]
    loudest = max(map(abs, values))
    path = CONTENT / "Audio" / f"{name}.wav"
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as file:
        file.setparams((1, 2, RATE, len(values), "NONE", "not compressed"))
        file.writeframes(struct.pack(f"<{len(values)}h", *(round(value / loudest * peak * 32767) for value in values)))
    write_text(path.with_name(path.name + ".ravenasset"), f"raven-asset 1\nid {CLIPS[name]}\nkind audio\n")


def low_pass(cutoff):
    """A one-pole low-pass filter; `cutoff` in hertz may change from call to call."""
    state = 0.0

    def step(value, hertz=cutoff):
        nonlocal state
        state += (value - state) * (1 - math.exp(-2 * math.pi * hertz / RATE))
        return state
    return step


def step_sound(thump, grit):
    """A boot on stone: a low thump with a little grit."""
    soften = low_pass(grit)
    return lambda time, noise: (math.sin(2 * math.pi * thump * time) * math.exp(-38 * time)
                                + 1.6 * soften(noise) * math.exp(-55 * time)) * min(1, time / 0.002)


def swing_sound():
    """Air parting: noise that rises to its middle and falls again."""
    soften, thin = low_pass(1500), low_pass(350)

    def sample(time, noise):
        shape = math.sin(math.pi * min(time / 0.22, 1)) ** 2
        air = soften(noise, 700 + 2600 * shape)
        return (air - thin(air)) * shape
    return sample


def hit_sound():
    """A blade on armor: a knock, and a few ringing tones that do not fit together."""
    soften = low_pass(2600)
    tones = ((523, 1.0, 14), (1187, 0.7, 18), (1961, 0.5, 24), (3109, 0.3, 32))
    return lambda time, noise: (1.8 * soften(noise) * math.exp(-90 * time)
                                + 0.5 * sum(size * math.sin(2 * math.pi * tone * time) * math.exp(-fade * time)
                                            for tone, size, fade in tones)) * min(1, time / 0.001)


write_clip("Hit", 0.32, hit_sound(), 0.6)
write_clip("Step1", 0.14, step_sound(92, 1500), 0.6)
write_clip("Step2", 0.14, step_sound(80, 1150), 0.6)
write_clip("Swing", 0.24, swing_sound(), 0.6)
for name, (asset, clips, body) in EVENTS.items():
    write_text(CONTENT / "Sounds" / f"{name}.ravensound",
               f"raven-sound 2\nid {asset}\n" + "".join(f"clip {CLIPS[clip]}\n" for clip in clips) + body)
