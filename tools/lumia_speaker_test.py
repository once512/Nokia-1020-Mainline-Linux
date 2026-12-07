#!/usr/bin/env python3
"""Run the protected speaker-to-microphone test on a booted Lumia 1020."""

import argparse
import base64
import hashlib
import math
import re
import statistics
import struct
import subprocess
import sys
import tempfile
import wave
from pathlib import Path

from lumia_audio import ALSA_BUILD, checked_shell, stage
from lumia_maximus import EQ_FIRMWARE, PROFILE, read_profile
from lumia_shell import run

ALSA_TOOLS = ALSA_BUILD / "alsa-userland/record-tools.tar.gz"
RATE = 48000
FREQUENCIES = (997, 1351, 1763)


def build_probe(workdir):
    def c_bytes(data):
        return ", ".join(f"0x{byte:02x}" for byte in data)

    profile = read_profile()
    with (workdir / "tfa-files.h").open("w") as header:
        for name, (filename, _) in PROFILE.items():
            data = profile[filename]
            header.write(f"static const u8 {name}[] = {{\n")
            for offset in range(0, len(data), 16):
                header.write(f"    {c_bytes(data[offset:offset + 16])},\n")
            header.write("};\n")

        eq = profile[EQ_FIRMWARE]
        header.write("static const u8 eq[][18] = {\n")
        for offset in range(0, len(eq), 18):
            header.write(f"    {{ {c_bytes(eq[offset:offset + 18])} }},\n")
        header.write("};\n")

    probe = workdir / "tfa-protect"
    subprocess.run([
        "arm-none-eabi-gcc", "-static", "-nostdlib", "-ffreestanding",
        "-fno-builtin", "-Os", "-fno-pie", "-fomit-frame-pointer",
        "-march=armv7-a", "-marm", "-Wall", "-Wextra", "-Werror",
        "-Wl,-z,noexecstack,-Ttext-segment=0x10000", "-I", str(workdir),
        "-o", str(probe), str(Path(__file__).with_name("lumia_speaker_probe.c")),
    ], check=True)
    return probe


def make_tones(workdir):
    raw = bytearray(8 * RATE * 4)
    frames = int(0.32 * RATE)
    for start, frequency in zip((2.1, 2.8, 3.5), FREQUENCIES):
        offset = round(start * RATE)
        for index in range(frames):
            envelope = min(1, index / 384, (frames - index) / 384)
            sample = int(envelope * 6200 * math.sin(math.tau * frequency * index / RATE))
            struct.pack_into("<hh", raw, (offset + index) * 4, sample, sample)
    path = workdir / "speaker-test.pcm"
    path.write_bytes(raw)
    return path


def check_recording(path):
    with wave.open(str(path), "rb") as recording:
        if (recording.getframerate(), recording.getsampwidth(), recording.getnchannels()) != (RATE, 2, 1):
            raise ValueError("Expected 48 kHz, 16-bit mono WAV")
        frames = recording.getnframes()
        samples = struct.unpack(f"<{frames}h", recording.readframes(frames))
    if frames != 10 * RATE:
        raise ValueError(f"Expected ten seconds of capture, got {frames} frames")

    length, hop = 4800, 1200
    window = [0.5 - 0.5 * math.cos(math.tau * i / (length - 1)) for i in range(length)]
    norm = 2 / sum(window)
    peaks = []
    results = []
    for frequency in FREQUENCIES:
        coefficient = 2 * math.cos(math.tau * frequency / RATE)
        magnitudes = []
        for start in range(0, frames - length + 1, hop):
            previous = older = 0.0
            for sample, weight in zip(samples[start:start + length], window):
                previous, older = sample * weight + coefficient * previous - older, previous
            energy = previous**2 + older**2 - coefficient * previous * older
            magnitudes.append(norm * math.sqrt(max(0, energy)))
        peak = max(magnitudes)
        when = (magnitudes.index(peak) * hop + length / 2) / RATE
        db = 20 * math.log10(max(peak, 1e-10) / max(statistics.median(magnitudes), 1e-10))
        if db < 20 or not 2.1 <= when <= 5.0:
            raise ValueError(f"Tone check failed for {frequency} Hz at {when:.3f} s ({db:.1f} dB)")
        peaks.append(when)
        results.append(f"{frequency} Hz  {when:.3f} s  {db:+.1f} dB above median at that frequency")
    if any(not 0.45 <= later - earlier <= 0.95 for earlier, later in zip(peaks, peaks[1:])):
        raise ValueError(f"Unexpected tone spacing at {peaks}")
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True, help="path for the captured WAV")
    args = parser.parse_args()
    if args.output.suffix.lower() != ".wav":
        parser.error("--output must have a .wav extension")
    args.output.parent.mkdir(parents=True, exist_ok=True)

    checked_shell(
        "tr '\\000' '\\n' </proc/device-tree/compatible | grep -Fx nokia,eos"
        " && test -c /dev/snd/pcmC0D2p && test -c /dev/snd/pcmC0D0c"
    )
    backend, = checked_shell(
        "if test -d /proc/device-tree/sound/mi2s-playback-dai-link/codec; then"
        " ls -d /sys/bus/i2c/drivers/lumia-maximus/*-0034 >/dev/null && echo asoc;"
        " else echo prototype; fi"
    )
    with tempfile.TemporaryDirectory(prefix="lumia-speaker-") as directory:
        workdir = Path(directory)
        if backend == "prototype":
            stage(build_probe(workdir), "/tmp/tfa-protect")
            checked_shell("chmod +x /tmp/tfa-protect")
        stage(make_tones(workdir), "/tmp/speaker-test.pcm")
    stage(ALSA_TOOLS, "/tmp/lumia-record-tools.tar.gz")
    checked_shell(
        "mkdir -p /tmp/lumia-record && tar xzf /tmp/lumia-record-tools.tar.gz -C /tmp/lumia-record"
    )

    output = run(f"""
set -e
backend={backend}
echo "Speaker backend is $backend"
a=/tmp/lumia-record
export ALSA_CONFIG_PATH="$a/speaker-test.conf" LD_LIBRARY_PATH="$a/lib:$a/usr/lib"
printf '%s\\n' 'pcm.lumia {{ type hw card 0 device 0 }} ctl.lumia {{ type hw card 0 }}' \\
    'pcm.speaker {{ type hw card 0 device 2 }} ctl.speaker {{ type hw card 0 }}' >"$ALSA_CONFIG_PATH"
loader="$a/lib/ld-musl-armhf.so.1"
if [ "$backend" = prototype ]; then
    "$loader" "$a/usr/bin/amixer" -D speaker cset name="PRI_MI2S_RX Audio Mixer MultiMedia2" 1
fi
"$loader" "$a/usr/bin/amixer" -D lumia cset name="MultiMedia1 Mixer SLIMBUS_0_TX" 1
rm -f /tmp/speaker-loopback.wav
"$loader" "$a/usr/bin/arecord" -D lumia -M -t wav -f S16_LE -r 48000 -c 1 -d 10 /tmp/speaker-loopback.wav &
recorder=$!
sleep 0.5
"$loader" "$a/usr/bin/aplay" -D speaker -t raw -f S16_LE -r 48000 -c 2 /tmp/speaker-test.pcm &
player=$!
sleep 1
grep '^state: RUNNING' /proc/asound/card0/pcm2p/sub0/status >/dev/null
grep '^state: RUNNING' /proc/asound/card0/pcm0c/sub0/status >/dev/null
if [ "$backend" = prototype ]; then /tmp/tfa-protect; fi
wait "$player"
wait "$recorder"
sha256sum /tmp/speaker-loopback.wav
echo LUMIA_SPEAKER_OK
""", timeout=20)
    log = args.output.with_suffix(".log")
    log.write_text(output)
    print(output.strip())
    if not output.rstrip().endswith("LUMIA_SPEAKER_OK"):
        raise RuntimeError(f"On-device test failed. See {log}")
    match = re.search(r"^([0-9a-f]{64})  /tmp/speaker-loopback\.wav$", output, re.MULTILINE)
    data = base64.b64decode(run("base64 /tmp/speaker-loopback.wav", timeout=20))
    if not match or hashlib.sha256(data).hexdigest() != match[1]:
        raise RuntimeError("WAV transfer failed SHA-256 verification")
    args.output.write_bytes(data)
    with log.open("a") as report:
        for result in check_recording(args.output):
            print(result)
            report.write(result + "\n")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit(f"Speaker test failed: {error}")
