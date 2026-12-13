from __future__ import annotations

import os
from dataclasses import dataclass
from pathlib import Path

SERVER_DIR = Path(__file__).resolve().parent.parent
ENV_PATH = SERVER_DIR / ".env"


def _load_dotenv(path: Path) -> None:
    """Minimal .env loader; existing environment variables win."""
    if not path.exists():
        return
    for raw in path.read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("export "):
            line = line[7:].strip()
        key, sep, value = line.partition("=")
        if not sep:
            continue
        key = key.strip()
        value = value.strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
            value = value[1:-1]
        if key:
            os.environ.setdefault(key, value)


def _env_str(name: str, default: str) -> str:
    return os.environ.get(name, default).strip()


def _env_int(name: str, default: int) -> int:
    try:
        return int(_env_str(name, str(default)))
    except ValueError:
        return default


def _env_float(name: str, default: float) -> float:
    try:
        return float(_env_str(name, str(default)))
    except ValueError:
        return default


def _env_bool(name: str, default: bool = False) -> bool:
    return _env_str(name, "1" if default else "0").lower() in ("1", "true", "yes", "on")


@dataclass(frozen=True)
class Config:
    api_key: str
    base_url: str
    siliconflow_trust_env: bool
    device_token: str
    asr_model: str
    llm_model: str
    tts_model: str
    tts_voice: str
    tts_sample_rate: int
    bind_host: str
    bind_port: int
    mock: bool
    ffmpeg_bin: str
    max_body_bytes: int
    rate_limit_per_min: int
    voice_total_timeout: float
    asr_timeout: float
    llm_timeout: float
    tts_timeout: float
    tts_first_chunk_timeout: float
    tts_response_format: str
    tts_pcm_mode: str
    asr_transcode: str
    max_reply_chars: int
    max_tts_chars: int
    history_turns: int
    llm_temperature: float
    llm_max_tokens: int
    log_text: bool
    save_audio: bool
    save_audio_dir: str


def load_config() -> Config:
    _load_dotenv(ENV_PATH)
    return Config(
        api_key=_env_str("SILICONFLOW_API_KEY", ""),
        base_url=_env_str("SILICONFLOW_BASE_URL", "https://api.siliconflow.cn/v1"),
        siliconflow_trust_env=_env_bool("SILICONFLOW_TRUST_ENV", False),
        device_token=_env_str("DEVICE_TOKEN", "change-me"),
        asr_model=_env_str("ASR_MODEL", "FunAudioLLM/SenseVoiceSmall"),
        llm_model=_env_str("LLM_MODEL", "deepseek-ai/DeepSeek-V3.2"),
        tts_model=_env_str("TTS_MODEL", "FunAudioLLM/CosyVoice2-0.5B"),
        tts_voice=_env_str("TTS_VOICE", "FunAudioLLM/CosyVoice2-0.5B:claire"),
        tts_sample_rate=_env_int("TTS_SAMPLE_RATE", 16000),
        bind_host=_env_str("BIND_HOST", "127.0.0.1"),
        bind_port=_env_int("BIND_PORT", 8787),
        mock=_env_bool("MOCK", False),
        ffmpeg_bin=_env_str("FFMPEG_BIN", "ffmpeg"),
        max_body_bytes=_env_int("MAX_BODY_BYTES", 1_048_576),
        rate_limit_per_min=_env_int("RATE_LIMIT_PER_MIN", 10),
        voice_total_timeout=_env_float("VOICE_TOTAL_TIMEOUT", 30.0),
        asr_timeout=_env_float("ASR_TIMEOUT", 12.0),
        llm_timeout=_env_float("LLM_TIMEOUT", 12.0),
        tts_timeout=_env_float("TTS_TIMEOUT", 30.0),
        tts_first_chunk_timeout=_env_float("TTS_FIRST_CHUNK_TIMEOUT", 8.0),
        tts_response_format=_env_str("TTS_RESPONSE_FORMAT", "pcm").lower(),
        tts_pcm_mode=_env_str("TTS_PCM_MODE", "passthrough").lower(),
        asr_transcode=_env_str("ASR_TRANSCODE", "auto").lower(),
        max_reply_chars=_env_int("MAX_REPLY_CHARS", 120),
        max_tts_chars=_env_int("MAX_TTS_CHARS", 500),
        history_turns=_env_int("HISTORY_TURNS", 3),
        llm_temperature=_env_float("LLM_TEMPERATURE", 0.7),
        llm_max_tokens=_env_int("LLM_MAX_TOKENS", 200),
        log_text=_env_bool("LOG_TEXT", False),
        save_audio=_env_bool("SAVE_AUDIO", False),
        save_audio_dir=_env_str("SAVE_AUDIO_DIR", str(SERVER_DIR / "debug_audio")),
    )
