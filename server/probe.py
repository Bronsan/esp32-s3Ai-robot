"""Stage 8A probe: exercise SiliconFlow ASR, LLM and TTS directly.

Usage (from the server directory, or with an absolute path):
    python probe.py --wav path/to/chinese_16k_mono.wav

The probe never prints the API key. It saves TTS samples to server/debug_audio/
(ignored by git) so the PC can play them back.
"""

from __future__ import annotations

import argparse
import asyncio
import json
import sys
import time
from pathlib import Path
from typing import AsyncIterator

from app.audio import parse_wav, pcm_stats, wav_from_pcm, wav_to_mp3
from app.config import SERVER_DIR, load_config
from app.provider import (
    MockProvider,
    ProviderError,
    SiliconFlowProvider,
    SYSTEM_PROMPT,
)


def _header(title: str) -> None:
    print(f"\n=== {title} ===")


def _safe_error(exc: Exception) -> str:
    if isinstance(exc, ProviderError):
        return f"{exc.code}: {exc.message}"
    message = str(exc).strip()
    return message[:300] if message else type(exc).__name__


async def _collect(stream: AsyncIterator[bytes]) -> bytes:
    chunks: list[bytes] = []
    try:
        async for chunk in stream:
            if chunk:
                chunks.append(chunk)
    finally:
        close = getattr(stream, "aclose", None)
        if close is not None:
            await close()
    return b"".join(chunks)


async def probe(wav_path: Path, text: str, out_dir: Path) -> int:
    cfg = load_config()
    results: dict[str, bool | None] = {
        "asr_wav": None,
        "asr_mp3": None,
        "llm": None,
        "tts_wav": None,
        "tts_pcm": None,
    }

    if cfg.mock:
        print("MOCK=1: using MockProvider; real format checks are skipped.")
        backend = MockProvider(cfg)
    else:
        if not cfg.api_key:
            print("SILICONFLOW_API_KEY is not set. Put it in server/.env; do not paste it into chat.")
            return 2
        backend = SiliconFlowProvider(cfg)

    try:
        wav = wav_path.read_bytes()
        try:
            info = parse_wav(wav)
            print(
                f"Input WAV: {wav_path.name} ({len(wav)} bytes), "
                f"{info.sample_rate} Hz, {info.channels} ch, {info.bits_per_sample} bit, "
                f"{info.duration_s:.2f}s"
            )
        except Exception as exc:
            print(f"Input is not a parseable WAV: {exc}")
            return 2

        _header("ASR: WAV passthrough")
        transcript = ""
        started = time.perf_counter()
        try:
            transcript = await backend.asr(wav, allow_fallback=False)
            elapsed = time.perf_counter() - started
            results["asr_wav"] = True
            print(f"PASS  {elapsed:.2f}s  text={transcript!r}")
        except Exception as exc:
            elapsed = time.perf_counter() - started
            print(f"FAIL  {elapsed:.2f}s  {_safe_error(exc)}")

        _header("ASR: MP3 fallback")
        if cfg.mock:
            print("SKIP (mock)")
        else:
            try:
                started = time.perf_counter()
                mp3 = wav_to_mp3(wav, cfg.ffmpeg_bin)
                convert_s = time.perf_counter() - started
                started = time.perf_counter()
                mp3_text = await backend.asr_bytes(mp3, "audio.mp3", "audio/mpeg")
                elapsed = time.perf_counter() - started
                results["asr_mp3"] = True
                print(f"PASS  convert {convert_s:.2f}s, ASR {elapsed:.2f}s ({len(mp3)} bytes)  text={mp3_text!r}")
            except Exception as exc:
                print(f"FAIL  {_safe_error(exc)}")

        _header("LLM")
        reply = ""
        user_text = transcript or text
        try:
            started = time.perf_counter()
            reply, usage = await backend.chat(
                [
                    {"role": "system", "content": SYSTEM_PROMPT},
                    {"role": "user", "content": user_text},
                ]
            )
            elapsed = time.perf_counter() - started
            results["llm"] = True
            print(f"PASS  {elapsed:.2f}s  reply={reply!r}")
            print(f"usage={json.dumps(usage, ensure_ascii=False)}")
        except Exception as exc:
            print(f"FAIL  {_safe_error(exc)}")

        tts_text = (reply or text).strip()
        if len(tts_text) > 120:
            tts_text = tts_text[:120].rstrip()

        _header("TTS: WAV (format ground truth)")
        if cfg.mock:
            print("SKIP (mock)")
        else:
            try:
                started = time.perf_counter()
                wav_out = await _collect(backend.tts_stream(tts_text, response_format="wav"))
                elapsed = time.perf_counter() - started
                out_dir.mkdir(parents=True, exist_ok=True)
                wav_file = out_dir / "tts_probe.wav"
                wav_file.write_bytes(wav_out)
                try:
                    tts_info = parse_wav(wav_out)
                    matches = (
                        tts_info.sample_rate == 16000
                        and tts_info.channels == 1
                        and tts_info.bits_per_sample == 16
                        and tts_info.audio_format == 1
                    )
                    results["tts_wav"] = True
                    print(
                        f"PASS  {elapsed:.2f}s  {len(wav_out)} bytes  "
                        f"{tts_info.sample_rate} Hz / {tts_info.channels} ch / "
                        f"{tts_info.bits_per_sample} bit / {tts_info.duration_s:.2f}s"
                    )
                    print(f"      16000 mono 16-bit PCM: {'YES' if matches else 'NO'}")
                    print(f"      saved: {wav_file}")
                except Exception as exc:
                    results["tts_wav"] = False
                    print(f"FAIL  {elapsed:.2f}s  saved {len(wav_out)} bytes but header parse failed: {exc}")
                    print(f"      first 16 bytes: {wav_out[:16].hex()}")
                    print(f"      saved: {wav_file}")
            except Exception as exc:
                print(f"FAIL  {_safe_error(exc)}")

        _header("TTS: PCM stream")
        if cfg.mock:
            print("SKIP (mock)")
        else:
            pcm_file = out_dir / "tts_probe.pcm"
            stream = backend.tts_stream(tts_text, response_format="pcm")
            started = time.perf_counter()
            first_at: float | None = None
            total = 0
            chunks = 0
            data = bytearray()
            try:
                async for chunk in stream:
                    if not chunk:
                        continue
                    if first_at is None:
                        first_at = time.perf_counter() - started
                    total += len(chunk)
                    chunks += 1
                    data.extend(chunk)
            except Exception as exc:
                print(f"FAIL  stream error: {_safe_error(exc)}")
            finally:
                close = getattr(stream, "aclose", None)
                if close is not None:
                    await close()

            if data:
                out_dir.mkdir(parents=True, exist_ok=True)
                pcm_file.write_bytes(bytes(data))
                stats = pcm_stats(bytes(data), cfg.tts_sample_rate)
                results["tts_pcm"] = True
                elapsed = time.perf_counter() - started
                print(
                    f"PASS  first chunk {first_at if first_at is not None else -1:.3f}s, "
                    f"total {elapsed:.2f}s, {total} bytes in {chunks} chunks"
                )
                print(
                    f"      as s16le mono {cfg.tts_sample_rate} Hz: {stats.duration_s:.2f}s, "
                    f"peak={stats.peak}, rms={stats.rms:.1f}, "
                    f"min={stats.min_value}, max={stats.max_value}"
                )
                print(f"      saved: {pcm_file}")
                print(
                    f"      listen: ffplay -f s16le -ar {cfg.tts_sample_rate} -ac 1 {pcm_file}"
                )
            else:
                print("FAIL  no PCM bytes")

        _header("Summary")
        labels = {
            "asr_wav": "ASR raw WAV",
            "asr_mp3": "ASR MP3 fallback",
            "llm": "LLM reply",
            "tts_wav": "TTS WAV format",
            "tts_pcm": "TTS PCM stream",
        }
        for key, label in labels.items():
            value = results[key]
            print(f"{label:22s} {'SKIP' if value is None else ('PASS' if value else 'FAIL')}")
        failed = any(value is False for value in results.values())
        return 1 if failed else 0
    finally:
        await backend.aclose()


def main() -> int:
    parser = argparse.ArgumentParser(description="LOKUMI stage 8A SiliconFlow probe")
    parser.add_argument("--wav", required=True, help="WAV with Chinese speech (device target: 16 kHz mono 16-bit)")
    parser.add_argument("--text", default="你好，洛库米。今天过得怎么样？", help="LLM/TTS text fallback")
    parser.add_argument("--out", default=str(SERVER_DIR / "debug_audio"), help="output directory for TTS samples")
    args = parser.parse_args()
    wav_path = Path(args.wav)
    if not wav_path.is_file():
        print(f"WAV not found: {wav_path}")
        return 2
    return asyncio.run(probe(wav_path, args.text, Path(args.out)))


if __name__ == "__main__":
    sys.exit(main())
