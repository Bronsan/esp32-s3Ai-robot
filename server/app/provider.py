from __future__ import annotations

import asyncio
import json
import logging
from typing import AsyncIterator, Protocol

import httpx

from .audio import sine_pcm, wav_to_mp3
from .config import Config

log = logging.getLogger("lokumi.provider")

SYSTEM_PROMPT = (
    "你是 LOKUMI，一个桌面小机器人。"
    "用中文口语回答，简短自然，不超过120个汉字。"
    "不要输出 GPIO、引脚、接线或可执行命令；不要声称已经操作了硬件。"
    "用户要求控制硬件时，直接说明现在只能聊天。"
)

VOICES = {"alex", "benjamin", "charles", "david", "anna", "bella", "claire", "diana"}


class ProviderError(Exception):
    def __init__(self, code: str, message: str, *, status: int = 502, retryable: bool = False) -> None:
        super().__init__(message)
        self.code = code
        self.message = message
        self.status = status
        self.retryable = retryable


class Backend(Protocol):
    name: str

    async def asr(self, wav: bytes, *, allow_fallback: bool = True) -> str: ...

    async def asr_bytes(self, data: bytes, filename: str, content_type: str) -> str: ...

    async def chat(self, messages: list[dict]) -> tuple[str, dict]: ...

    def tts_stream(
        self,
        text: str,
        *,
        voice: str | None = None,
        response_format: str | None = None,
    ) -> AsyncIterator[bytes]: ...

    async def aclose(self) -> None: ...


class SiliconFlowProvider:
    name = "siliconflow"

    def __init__(self, cfg: Config) -> None:
        self.cfg = cfg
        self._client = httpx.AsyncClient(
            base_url=cfg.base_url.rstrip("/"),
            headers={"Authorization": f"Bearer {cfg.api_key}"},
            timeout=httpx.Timeout(cfg.tts_timeout, connect=5.0),
            trust_env=cfg.siliconflow_trust_env,
        )

    async def aclose(self) -> None:
        await self._client.aclose()

    def _voice(self, requested: str | None) -> str:
        voice = (requested or self.cfg.tts_voice).strip()
        if voice in VOICES:
            voice = f"{self.cfg.tts_model}:{voice}"
        return voice

    async def _post(self, path: str, **kwargs) -> httpx.Response:
        response = await self._client.post(path, **kwargs)
        response.raise_for_status()
        return response

    async def _with_retry(self, operation) -> httpx.Response:
        last_exc: Exception | None = None
        for attempt in (1, 2):
            try:
                return await operation()
            except httpx.HTTPStatusError as exc:
                last_exc = exc
                if exc.response.status_code < 500 or attempt == 2:
                    raise
            except httpx.TransportError as exc:
                last_exc = exc
                if attempt == 2:
                    raise
            await asyncio.sleep(0.5)
        assert last_exc is not None
        raise last_exc

    async def _asr_once(self, data: bytes, filename: str, content_type: str) -> str:
        response = await self._with_retry(
            lambda: self._post(
                "audio/transcriptions",
                data={"model": self.cfg.asr_model},
                files={"file": (filename, data, content_type)},
                timeout=self.cfg.asr_timeout,
            )
        )
        try:
            payload = response.json()
        except json.JSONDecodeError as exc:
            raise ProviderError("E_ASR", "ASR returned non-JSON") from exc
        text = payload.get("text") if isinstance(payload, dict) else None
        if not isinstance(text, str):
            raise ProviderError("E_ASR", "ASR response is missing text")
        return text.strip()

    async def asr_bytes(self, data: bytes, filename: str, content_type: str) -> str:
        return await self._asr_once(data, filename, content_type)

    async def asr(self, wav: bytes, *, allow_fallback: bool = True) -> str:
        if allow_fallback and self.cfg.asr_transcode == "always":
            mp3 = await asyncio.to_thread(wav_to_mp3, wav, self.cfg.ffmpeg_bin)
            return await self._asr_once(mp3, "audio.mp3", "audio/mpeg")
        try:
            return await self._asr_once(wav, "audio.wav", "audio/wav")
        except httpx.HTTPStatusError as exc:
            status = exc.response.status_code
            if not allow_fallback or self.cfg.asr_transcode == "never" or status not in (400, 415, 422):
                raise
            log.info("ASR rejected WAV (HTTP %s); retrying as MP3", status)
        mp3 = await asyncio.to_thread(wav_to_mp3, wav, self.cfg.ffmpeg_bin)
        return await self._asr_once(mp3, "audio.mp3", "audio/mpeg")

    async def chat(self, messages: list[dict]) -> tuple[str, dict]:
        payload = {
            "model": self.cfg.llm_model,
            "messages": messages,
            "max_tokens": self.cfg.llm_max_tokens,
            "temperature": self.cfg.llm_temperature,
            "stream": False,
        }
        response = await self._with_retry(
            lambda: self._post("chat/completions", json=payload, timeout=self.cfg.llm_timeout)
        )
        try:
            data = response.json()
        except json.JSONDecodeError as exc:
            raise ProviderError("E_LLM", "LLM returned non-JSON") from exc
        try:
            content = data["choices"][0]["message"]["content"]
        except (KeyError, IndexError, TypeError) as exc:
            raise ProviderError("E_LLM", "LLM response is missing choices") from exc
        if not isinstance(content, str) or not content.strip():
            raise ProviderError("E_LLM", "LLM returned an empty reply")
        usage = data.get("usage") if isinstance(data, dict) else None
        if not isinstance(usage, dict):
            usage = {}
        return content.strip(), usage

    def tts_stream(
        self,
        text: str,
        *,
        voice: str | None = None,
        response_format: str | None = None,
    ) -> AsyncIterator[bytes]:
        fmt = (response_format or self.cfg.tts_response_format).lower()
        return self._tts_gen(text, self._voice(voice), fmt)

    async def _tts_gen(self, text: str, voice: str, response_format: str) -> AsyncIterator[bytes]:
        payload = {
            "model": self.cfg.tts_model,
            "input": text,
            "voice": voice,
            "response_format": response_format,
            "sample_rate": self.cfg.tts_sample_rate,
            "stream": True,
        }
        try:
            async with self._client.stream(
                "POST", "audio/speech", json=payload, timeout=self.cfg.tts_timeout
            ) as response:
                if response.status_code >= 400:
                    await response.aread()
                    raise ProviderError(
                        "E_TTS",
                        f"TTS upstream returned HTTP {response.status_code}",
                        retryable=response.status_code >= 500,
                    )
                async for chunk in response.aiter_bytes():
                    if chunk:
                        yield chunk
        except httpx.TransportError as exc:
            raise ProviderError(
                "E_TTS", f"TTS transport error ({type(exc).__name__}: {exc})", retryable=True
            ) from exc


class MockProvider:
    name = "mock"

    def __init__(self, cfg: Config) -> None:
        self.cfg = cfg

    async def aclose(self) -> None:
        return None

    async def asr_bytes(self, data: bytes, filename: str, content_type: str) -> str:
        return "你好，洛库米。"

    async def asr(self, wav: bytes, *, allow_fallback: bool = True) -> str:
        return await self.asr_bytes(wav, "audio.wav", "audio/wav")

    async def chat(self, messages: list[dict]) -> tuple[str, dict]:
        return "我在呢。今天想聊点什么？", {"total_tokens": 0}

    def tts_stream(
        self,
        text: str,
        *,
        voice: str | None = None,
        response_format: str | None = None,
    ) -> AsyncIterator[bytes]:
        return self._tts_gen()

    async def _tts_gen(self) -> AsyncIterator[bytes]:
        pcm = sine_pcm(1.0)
        for offset in range(0, len(pcm), 3200):
            await asyncio.sleep(0.01)
            yield pcm[offset : offset + 3200]
