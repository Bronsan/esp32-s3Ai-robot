from __future__ import annotations

import asyncio
import hmac
import json
import logging
import re
import shutil
import time
from collections import defaultdict, deque
from contextlib import asynccontextmanager
from pathlib import Path
from typing import AsyncIterator

import httpx
import uvicorn
from fastapi import Depends, FastAPI, Header, Request
from fastapi.responses import JSONResponse, StreamingResponse

from .audio import WavError, validate_device_wav
from .config import Config, load_config
from .provider import Backend, MockProvider, ProviderError, SiliconFlowProvider, SYSTEM_PROMPT

log = logging.getLogger("lokumi.server")

SERVICE_VERSION = "0.1.0"
MIN_TTS_FIRST_BYTES = 3200  # 100 ms of s16le mono 16 kHz


class ApiError(Exception):
    def __init__(self, status: int, code: str, message: str) -> None:
        super().__init__(message)
        self.status = status
        self.code = code
        self.message = message


class RateLimiter:
    def __init__(self, per_minute: int) -> None:
        self.per_minute = max(1, per_minute)
        self._hits: dict[str, deque[float]] = defaultdict(deque)

    def check(self, key: str) -> None:
        now = time.monotonic()
        window = self._hits[key]
        cutoff = now - 60.0
        while window and window[0] < cutoff:
            window.popleft()
        if len(window) >= self.per_minute:
            retry_after = max(1, int(60.0 - (now - window[0])) + 1)
            raise ApiError(429, "E_RATE", f"rate limit exceeded; retry in {retry_after}s")
        window.append(now)


class SessionStore:
    def __init__(self, turns: int) -> None:
        self.turns = max(0, turns)
        self._history: dict[str, deque[dict]] = defaultdict(
            lambda: deque(maxlen=max(2, self.turns * 2))
        )

    def get(self, session_id: str) -> list[dict]:
        if not self.turns:
            return []
        return list(self._history.get(session_id, ()))

    def append(self, session_id: str, transcript: str, reply: str) -> None:
        if not self.turns:
            return
        history = self._history[session_id]
        history.append({"role": "user", "content": transcript})
        history.append({"role": "assistant", "content": reply})


def _session_id(raw: str | None) -> str:
    if not raw:
        return "default"
    cleaned = re.sub(r"[^A-Za-z0-9_.:-]", "", raw)[:64]
    return cleaned or "default"


def _save_audio(cfg: Config, tag: str, data: bytes, suffix: str) -> None:
    if not cfg.save_audio:
        return
    try:
        directory = Path(cfg.save_audio_dir)
        directory.mkdir(parents=True, exist_ok=True)
        name = f"{tag}_{int(time.time() * 1000)}{suffix}"
        (directory / name).write_bytes(data)
        log.info("saved debug audio %s (%d bytes)", name, len(data))
    except OSError as exc:
        log.warning("could not save debug audio: %s", exc)


def create_app(cfg: Config | None = None) -> FastAPI:
    cfg = cfg or load_config()
    limiter = RateLimiter(cfg.rate_limit_per_min)
    sessions = SessionStore(cfg.history_turns)

    if cfg.mock:
        backend: Backend = MockProvider(cfg)
    else:
        if not cfg.api_key:
            raise RuntimeError(
                "SILICONFLOW_API_KEY is required; set it in server/.env or use MOCK=1"
            )
        if not cfg.device_token or cfg.device_token == "change-me":
            log.warning("DEVICE_TOKEN is still the default; change it before LAN use")
        if not shutil.which(cfg.ffmpeg_bin):
            raise RuntimeError(f"ffmpeg not found ({cfg.ffmpeg_bin}); install it or set FFMPEG_BIN")
        backend = SiliconFlowProvider(cfg)

    @asynccontextmanager
    async def lifespan(_app: FastAPI):
        yield
        await backend.aclose()

    app = FastAPI(title="LOKUMI voice server", version=SERVICE_VERSION, lifespan=lifespan)
    app.state.config = cfg
    app.state.backend = backend

    @app.exception_handler(ApiError)
    async def _api_error(_request: Request, exc: ApiError) -> JSONResponse:
        return JSONResponse(
            status_code=exc.status,
            content={"error": {"code": exc.code, "message": exc.message}},
        )

    @app.exception_handler(ProviderError)
    async def _provider_error(_request: Request, exc: ProviderError) -> JSONResponse:
        log.warning("provider error %s: %s", exc.code, exc.message)
        return JSONResponse(
            status_code=exc.status,
            content={"error": {"code": exc.code, "message": exc.message}},
        )

    @app.exception_handler(WavError)
    async def _wav_error(_request: Request, exc: WavError) -> JSONResponse:
        return JSONResponse(
            status_code=415,
            content={"error": {"code": "E_WAV", "message": str(exc)}},
        )

    @app.exception_handler(httpx.HTTPStatusError)
    async def _upstream_status(_request: Request, exc: httpx.HTTPStatusError) -> JSONResponse:
        status = exc.response.status_code
        code = "E_AUTH" if status in (401, 403) else "E_NET"
        log.warning("upstream HTTP %s", status)
        return JSONResponse(
            status_code=502,
            content={"error": {"code": code, "message": f"upstream HTTP {status}"}},
        )

    @app.exception_handler(httpx.TransportError)
    async def _upstream_transport(_request: Request, exc: httpx.TransportError) -> JSONResponse:
        log.warning("upstream transport error (%s)", type(exc).__name__)
        return JSONResponse(
            status_code=504,
            content={"error": {"code": "E_NET", "message": "upstream network error"}},
        )

    @app.exception_handler(Exception)
    async def _internal(_request: Request, exc: Exception) -> JSONResponse:
        log.exception("unhandled error: %s", type(exc).__name__)
        return JSONResponse(
            status_code=500,
            content={"error": {"code": "E_INTERNAL", "message": "internal server error"}},
        )

    def require_token(x_device_token: str | None = Header(default=None)) -> str:
        if not x_device_token or not hmac.compare_digest(x_device_token, cfg.device_token):
            raise ApiError(401, "E_AUTH", "missing or invalid X-Device-Token")
        return x_device_token

    async def limited(token: str = Depends(require_token)) -> str:
        limiter.check(token)
        return token

    def check_audio_content_type(request: Request) -> None:
        ctype = request.headers.get("content-type", "").split(";")[0].strip().lower()
        if ctype not in ("audio/wav", "audio/x-wav", "audio/wave"):
            raise ApiError(415, "E_CTYPE", "expected Content-Type: audio/wav")

    async def read_body(request: Request) -> bytes:
        declared = request.headers.get("content-length")
        if declared:
            try:
                length = int(declared)
            except ValueError:
                raise ApiError(400, "E_LENGTH", "invalid Content-Length") from None
            if length > cfg.max_body_bytes:
                raise ApiError(413, "E_BODY", f"body exceeds {cfg.max_body_bytes} bytes")
        chunks: list[bytes] = []
        total = 0
        async for chunk in request.stream():
            total += len(chunk)
            if total > cfg.max_body_bytes:
                raise ApiError(413, "E_BODY", f"body exceeds {cfg.max_body_bytes} bytes")
            chunks.append(chunk)
        return b"".join(chunks)

    @app.get("/health")
    async def health() -> dict:
        return {
            "ok": True,
            "service": "lokumi-voice",
            "version": SERVICE_VERSION,
            "provider": backend.name,
            "mock": cfg.mock,
            "ffmpeg": bool(shutil.which(cfg.ffmpeg_bin)),
            "asr_model": cfg.asr_model,
            "llm_model": cfg.llm_model,
            "tts_model": cfg.tts_model,
            "tts": {
                "format": cfg.tts_response_format,
                "sample_rate": cfg.tts_sample_rate,
                "pcm_mode": cfg.tts_pcm_mode,
            },
            "limits": {
                "max_body_bytes": cfg.max_body_bytes,
                "rate_limit_per_min": cfg.rate_limit_per_min,
            },
        }

    @app.get("/v1/config")
    async def client_config(token: str = Depends(limited)) -> dict:
        return {
            "sample_rate": 16000,
            "channels": 1,
            "bits": 16,
            "max_seconds": 15,
            "tts": {
                "format": cfg.tts_response_format,
                "sample_rate": cfg.tts_sample_rate,
            },
        }

    @app.post("/v1/asr")
    async def asr(request: Request, token: str = Depends(limited)) -> dict:
        check_audio_content_type(request)
        body = await read_body(request)
        validate_device_wav(body)
        _save_audio(cfg, "asr", body, ".wav")
        text = await backend.asr(body)
        if not text:
            raise ApiError(422, "E_ASR_EMPTY", "no speech recognized")
        if cfg.log_text:
            log.info("ASR text: %s", text)
        return {"text": text}

    @app.post("/v1/voice")
    async def voice(request: Request, token: str = Depends(limited)) -> dict:
        check_audio_content_type(request)
        body = await read_body(request)
        validate_device_wav(body)
        _save_audio(cfg, "voice", body, ".wav")
        session_id = _session_id(request.headers.get("x-session-id"))

        async def pipeline() -> tuple[str, str, dict]:
            transcript = await backend.asr(body)
            if not transcript:
                raise ApiError(422, "E_ASR_EMPTY", "no speech recognized")
            messages = [{"role": "system", "content": SYSTEM_PROMPT}]
            messages.extend(sessions.get(session_id))
            messages.append({"role": "user", "content": transcript})
            reply, usage = await backend.chat(messages)
            reply = reply.strip()
            if len(reply) > cfg.max_reply_chars:
                reply = reply[: cfg.max_reply_chars].rstrip()
            if not reply:
                raise ProviderError("E_LLM", "empty reply")
            return transcript, reply, usage

        try:
            transcript, reply, usage = await asyncio.wait_for(
                pipeline(), timeout=cfg.voice_total_timeout
            )
        except asyncio.TimeoutError as exc:
            raise ApiError(504, "E_TIMEOUT", "voice pipeline exceeded its 30 s budget") from exc

        sessions.append(session_id, transcript, reply)
        if cfg.log_text:
            log.info("VOICE sid=%s transcript=%s reply=%s", session_id, transcript, reply)
        else:
            log.info(
                "VOICE sid=%s ok (transcript %d chars, reply %d chars, tokens=%s)",
                session_id,
                len(transcript),
                len(reply),
                usage.get("total_tokens", "?"),
            )
        return {"transcript": transcript, "reply": reply}

    @app.post("/v1/tts")
    async def tts(request: Request, token: str = Depends(limited)):
        body = await read_body(request)
        try:
            payload = json.loads(body.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise ApiError(400, "E_JSON", "expected a JSON object") from exc
        if not isinstance(payload, dict):
            raise ApiError(400, "E_JSON", "expected a JSON object")
        text = payload.get("text")
        if not isinstance(text, str) or not text.strip():
            raise ApiError(400, "E_TEXT", "text is required")
        text = text.strip()
        if len(text) > cfg.max_tts_chars:
            raise ApiError(400, "E_TEXT_TOO_LONG", f"text exceeds {cfg.max_tts_chars} characters")
        voice = payload.get("voice")
        if voice is not None and not isinstance(voice, str):
            raise ApiError(400, "E_VOICE", "voice must be a string")

        async def prefetch(stream: AsyncIterator[bytes]) -> tuple[AsyncIterator[bytes], bytes]:
            chunks: list[bytes] = []
            total = 0
            async for chunk in stream:
                if not chunk:
                    continue
                chunks.append(chunk)
                total += len(chunk)
                if total >= MIN_TTS_FIRST_BYTES:
                    break
            return stream, b"".join(chunks)

        async def close_stream(stream: AsyncIterator[bytes] | None) -> None:
            if stream is None:
                return
            close = getattr(stream, "aclose", None)
            if close is not None:
                await close()

        agen: AsyncIterator[bytes] | None = None
        prefetched = b""
        for attempt in (1, 2):
            candidate: AsyncIterator[bytes] | None = None
            try:
                candidate = backend.tts_stream(text, voice=voice)
                agen, prefetched = await asyncio.wait_for(
                    prefetch(candidate), timeout=cfg.tts_first_chunk_timeout
                )
                break
            except asyncio.TimeoutError as exc:
                await close_stream(candidate)
                if attempt == 2:
                    raise ApiError(504, "E_TTS_TIMEOUT", "TTS first audio chunk timed out") from exc
            except (ProviderError, httpx.TransportError) as exc:
                await close_stream(candidate)
                retryable = getattr(exc, "retryable", True)
                if not retryable or attempt == 2:
                    raise
            await asyncio.sleep(0.5)

        if agen is None:
            raise ApiError(502, "E_TTS", "TTS failed to produce audio")
        if not prefetched:
            raise ApiError(502, "E_TTS_EMPTY", "TTS returned no audio")
        if len(prefetched) < MIN_TTS_FIRST_BYTES:
            await close_stream(agen)
            raise ApiError(502, "E_TTS_SHORT", "TTS audio is shorter than 100 ms")

        async def stream_body() -> AsyncIterator[bytes]:
            sent = 0
            try:
                sent += len(prefetched)
                yield prefetched
                async for chunk in agen:
                    if chunk:
                        sent += len(chunk)
                        yield chunk
            except (ProviderError, httpx.TransportError) as exc:
                log.warning("TTS stream aborted after %d bytes (%s)", sent, type(exc).__name__)
                raise
            finally:
                await close_stream(agen)

        headers = {
            "X-Sample-Rate": str(cfg.tts_sample_rate),
            "X-Channels": "1",
            "X-Bits": "16",
            "Cache-Control": "no-store",
        }
        return StreamingResponse(stream_body(), media_type="audio/pcm", headers=headers)

    return app


app = create_app()


if __name__ == "__main__":
    _cfg = app.state.config
    uvicorn.run(app, host=_cfg.bind_host, port=_cfg.bind_port, log_level="info")
