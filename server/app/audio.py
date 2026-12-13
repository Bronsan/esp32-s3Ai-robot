from __future__ import annotations

import math
import struct
import subprocess
import sys
import tempfile
from array import array
from dataclasses import dataclass
from pathlib import Path

DEVICE_SAMPLE_RATE = 16000
DEVICE_CHANNELS = 1
DEVICE_BITS = 16
DEVICE_BLOCK_ALIGN = DEVICE_CHANNELS * DEVICE_BITS // 8
MIN_DURATION_S = 0.1
MAX_DURATION_S = 15.0


class WavError(ValueError):
    """The uploaded audio is not an acceptable device WAV."""


@dataclass(frozen=True)
class WavInfo:
    audio_format: int
    channels: int
    sample_rate: int
    bits_per_sample: int
    data_offset: int
    data_size: int
    duration_s: float


@dataclass(frozen=True)
class PcmStats:
    samples: int
    min_value: int
    max_value: int
    rms: float
    peak: int
    duration_s: float


def parse_wav(data: bytes) -> WavInfo:
    """Parse RIFF/WAVE chunks; tolerate extra chunks and truncated data tails."""
    if len(data) < 12 or data[0:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise WavError("not a RIFF/WAVE file")
    pos = 12
    fmt: tuple[int, int, int, int] | None = None
    data_offset: int | None = None
    data_size: int | None = None
    while pos + 8 <= len(data):
        chunk_id = data[pos : pos + 4]
        (chunk_size,) = struct.unpack_from("<I", data, pos + 4)
        body = pos + 8
        if body + chunk_size > len(data):
            chunk_size = max(0, len(data) - body)
        if chunk_id == b"fmt ":
            if chunk_size < 16:
                raise WavError("fmt chunk too short")
            audio_format, channels, sample_rate, _byte_rate, _block_align, bits = struct.unpack_from(
                "<HHIIHH", data, body
            )
            fmt = (audio_format, channels, sample_rate, bits)
        elif chunk_id == b"data":
            data_offset = body
            data_size = chunk_size
        pos = body + chunk_size + (chunk_size & 1)
    if fmt is None or data_offset is None or data_size is None:
        raise WavError("missing fmt or data chunk")
    audio_format, channels, sample_rate, bits = fmt
    if sample_rate <= 0 or channels <= 0 or bits <= 0:
        raise WavError("invalid fmt values")
    duration = data_size / (sample_rate * channels * (bits // 8))
    return WavInfo(audio_format, channels, sample_rate, bits, data_offset, data_size, duration)


def validate_device_wav(data: bytes) -> WavInfo:
    info = parse_wav(data)
    if info.audio_format != 1:
        raise WavError(f"expected PCM (format 1), got format {info.audio_format}")
    if info.channels != DEVICE_CHANNELS:
        raise WavError(f"expected mono, got {info.channels} channels")
    if info.sample_rate != DEVICE_SAMPLE_RATE:
        raise WavError(f"expected {DEVICE_SAMPLE_RATE} Hz, got {info.sample_rate} Hz")
    if info.bits_per_sample != DEVICE_BITS:
        raise WavError(f"expected 16-bit, got {info.bits_per_sample}-bit")
    if info.data_size <= 0:
        raise WavError("empty audio data")
    if info.duration_s < MIN_DURATION_S:
        raise WavError(f"audio too short ({info.duration_s:.3f}s)")
    if info.duration_s > MAX_DURATION_S + 0.5:
        raise WavError(f"audio too long ({info.duration_s:.3f}s)")
    return info


def wav_from_pcm(
    pcm: bytes,
    sample_rate: int = DEVICE_SAMPLE_RATE,
    channels: int = DEVICE_CHANNELS,
    bits: int = DEVICE_BITS,
) -> bytes:
    if len(pcm) % 2:
        pcm = pcm[:-1]
    block_align = channels * bits // 8
    byte_rate = sample_rate * block_align
    header = struct.pack(
        "<4sI4s4sIHHIIHH4sI",
        b"RIFF",
        36 + len(pcm),
        b"WAVE",
        b"fmt ",
        16,
        1,
        channels,
        sample_rate,
        byte_rate,
        block_align,
        bits,
        b"data",
        len(pcm),
    )
    return header + pcm


def sine_pcm(
    seconds: float,
    freq: float = 440.0,
    amplitude: float = 0.13,
    sample_rate: int = DEVICE_SAMPLE_RATE,
) -> bytes:
    count = max(1, int(seconds * sample_rate))
    peak = int(32767 * max(0.0, min(1.0, amplitude)))
    samples = array("h", (int(peak * math.sin(2 * math.pi * freq * i / sample_rate)) for i in range(count)))
    if sys.byteorder != "little":
        samples.byteswap()
    return samples.tobytes()


def pcm_stats(pcm: bytes, sample_rate: int = DEVICE_SAMPLE_RATE) -> PcmStats:
    usable = len(pcm) - (len(pcm) % 2)
    samples = array("h")
    samples.frombytes(pcm[:usable])
    if sys.byteorder != "little":
        samples.byteswap()
    if not samples:
        return PcmStats(0, 0, 0, 0.0, 0, 0.0)
    total = 0
    peak = 0
    for sample in samples:
        total += sample * sample
        peak = max(peak, abs(sample))
    return PcmStats(
        samples=len(samples),
        min_value=min(samples),
        max_value=max(samples),
        rms=math.sqrt(total / len(samples)),
        peak=peak,
        duration_s=len(samples) / sample_rate,
    )


def wav_to_mp3(wav: bytes, ffmpeg_bin: str = "ffmpeg", bitrate: str = "32k") -> bytes:
    """Convert device WAV to mono MP3 for the ASR fallback path."""
    with tempfile.TemporaryDirectory(prefix="lokumi_asr_") as tmp:
        src = Path(tmp) / "in.wav"
        dst = Path(tmp) / "out.mp3"
        src.write_bytes(wav)
        proc = subprocess.run(
            [
                ffmpeg_bin,
                "-hide_banner",
                "-loglevel",
                "error",
                "-y",
                "-i",
                str(src),
                "-codec:a",
                "libmp3lame",
                "-b:a",
                bitrate,
                str(dst),
            ],
            capture_output=True,
            timeout=30,
        )
        if proc.returncode != 0 or not dst.exists() or dst.stat().st_size == 0:
            lines = proc.stderr.decode("utf-8", "replace").strip().splitlines()
            detail = lines[-1] if lines else f"exit code {proc.returncode}"
            raise RuntimeError(f"ffmpeg WAV->MP3 failed: {detail}")
        return dst.read_bytes()
