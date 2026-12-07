"""Read the extracted Lumia 1020 factory speaker profile."""

import math
import struct
from pathlib import Path

FACTORY_FILES = (
    Path(__file__).resolve().parents[1] / "extracted/mainos/Windows/system32/DRIVERS/maximus"
)
PROFILE = {
    "dsp1": ("dsp1.patch", 16),
    "dsp2": ("dsp2.patch", 2386),
    "model": ("Model.speaker", 423),
    "config": ("AudioDefault.config", 165),
    "preset": ("AudioMax.preset", 87),
}
EQ_FIRMWARE = "AudioBiquads.bin"


def read_profile():
    profile = {}
    for filename, size in PROFILE.values():
        data = (FACTORY_FILES / filename).read_bytes()
        if len(data) != size:
            raise ValueError(f"Unexpected RM-875 profile size for {filename}")
        profile[filename] = data

    lines = (FACTORY_FILES / "AudioBiquads.eq").read_text().rstrip("\0\r\n").splitlines()
    if len(lines) != 10:
        raise ValueError("Expected ten filters in the factory playback EQ")
    table = bytearray()
    for index, line in enumerate(lines, 1):
        number, *coeffs = line.split()
        if int(number) != index or len(coeffs) != 5:
            raise ValueError(f"Invalid EQ filter {index}")
        # Maximus converts five float32 coefficients to six signed 24-bit words.
        b0, b1, b2, a1, a2 = struct.unpack("5f", struct.pack("5f", *map(float, coeffs)))
        headroom = max(0, math.ceil(math.log2(max(map(abs, (b0, b1, b2, a1, a2))) + 2**-23)))
        scale = 2**(23 - headroom)
        values = [headroom, *(int(value * scale) for value in (-a2, -a1, b2, b1, b0))]
        table.extend(b"".join(value.to_bytes(3, "big", signed=True) for value in values))
    profile[EQ_FIRMWARE] = bytes(table)
    return profile
