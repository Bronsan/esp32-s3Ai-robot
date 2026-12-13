from __future__ import annotations

import os
import shutil
import unittest
from dataclasses import replace

os.environ["MOCK"] = "1"
os.environ["DEVICE_TOKEN"] = "test-token"
os.environ["RATE_LIMIT_PER_MIN"] = "1000"
os.environ["SAVE_AUDIO"] = "0"
os.environ["LOG_TEXT"] = "0"

from fastapi.testclient import TestClient  # noqa: E402

from app import audio  # noqa: E402
from app.config import load_config  # noqa: E402
from app.main import create_app  # noqa: E402

TOKEN = "test-token"


class VoiceApiTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.cfg = load_config()
        cls.app = create_app(cls.cfg)
        cls.client = TestClient(cls.app)
        cls.wav = audio.wav_from_pcm(audio.sine_pcm(0.25))

    @classmethod
    def tearDownClass(cls) -> None:
        cls.client.close()

    def audio_headers(self, token: str = TOKEN) -> dict[str, str]:
        return {"X-Device-Token": token, "Content-Type": "audio/wav"}

    def test_health_needs_no_auth(self) -> None:
        response = self.client.get("/health")
        self.assertEqual(response.status_code, 200)
        payload = response.json()
        self.assertTrue(payload["ok"])
        self.assertEqual(payload["provider"], "mock")

    def test_asr_requires_token(self) -> None:
        response = self.client.post(
            "/v1/asr", content=self.wav, headers={"Content-Type": "audio/wav"}
        )
        self.assertEqual(response.status_code, 401)
        self.assertEqual(response.json()["error"]["code"], "E_AUTH")

    def test_asr_rejects_wrong_token(self) -> None:
        response = self.client.post(
            "/v1/asr", content=self.wav, headers=self.audio_headers("wrong-token")
        )
        self.assertEqual(response.status_code, 401)

    def test_asr_accepts_device_wav(self) -> None:
        response = self.client.post("/v1/asr", content=self.wav, headers=self.audio_headers())
        self.assertEqual(response.status_code, 200)
        self.assertIn("你好", response.json()["text"])

    def test_asr_rejects_non_wav(self) -> None:
        response = self.client.post(
            "/v1/asr", content=b"not a wav", headers=self.audio_headers()
        )
        self.assertEqual(response.status_code, 415)
        self.assertEqual(response.json()["error"]["code"], "E_WAV")

    def test_asr_rejects_wrong_content_type(self) -> None:
        response = self.client.post(
            "/v1/asr",
            content=self.wav,
            headers={"X-Device-Token": TOKEN, "Content-Type": "application/octet-stream"},
        )
        self.assertEqual(response.status_code, 415)
        self.assertEqual(response.json()["error"]["code"], "E_CTYPE")

    def test_voice_returns_transcript_and_reply(self) -> None:
        response = self.client.post("/v1/voice", content=self.wav, headers=self.audio_headers())
        self.assertEqual(response.status_code, 200)
        payload = response.json()
        self.assertIn("你好", payload["transcript"])
        self.assertTrue(payload["reply"])
        self.assertLessEqual(len(payload["reply"]), 120)

    def test_tts_streams_pcm(self) -> None:
        response = self.client.post(
            "/v1/tts",
            json={"text": "你好，洛库米。"},
            headers={"X-Device-Token": TOKEN},
        )
        self.assertEqual(response.status_code, 200)
        self.assertEqual(response.headers["content-type"].split(";")[0], "audio/pcm")
        self.assertEqual(response.headers["x-sample-rate"], "16000")
        self.assertGreaterEqual(len(response.content), 3200)
        self.assertEqual(len(response.content) % 2, 0)

    def test_tts_rejects_empty_text(self) -> None:
        response = self.client.post(
            "/v1/tts", json={"text": "  "}, headers={"X-Device-Token": TOKEN}
        )
        self.assertEqual(response.status_code, 400)
        self.assertEqual(response.json()["error"]["code"], "E_TEXT")

    def test_tts_rejects_bad_json(self) -> None:
        response = self.client.post(
            "/v1/tts",
            content=b"{not-json",
            headers={"X-Device-Token": TOKEN, "Content-Type": "application/json"},
        )
        self.assertEqual(response.status_code, 400)
        self.assertEqual(response.json()["error"]["code"], "E_JSON")

    def test_tts_rejects_overlong_text(self) -> None:
        response = self.client.post(
            "/v1/tts", json={"text": "啊" * 501}, headers={"X-Device-Token": TOKEN}
        )
        self.assertEqual(response.status_code, 400)
        self.assertEqual(response.json()["error"]["code"], "E_TEXT_TOO_LONG")

    def test_body_limit(self) -> None:
        oversized = b"\x00" * (load_config().max_body_bytes + 1)
        response = self.client.post("/v1/asr", content=oversized, headers=self.audio_headers())
        self.assertEqual(response.status_code, 413)
        self.assertEqual(response.json()["error"]["code"], "E_BODY")

    def test_rate_limit(self) -> None:
        app = create_app(replace(self.cfg, rate_limit_per_min=2))
        with TestClient(app) as client:
            first = client.post("/v1/asr", content=self.wav, headers=self.audio_headers())
            second = client.post("/v1/asr", content=self.wav, headers=self.audio_headers())
            third = client.post("/v1/asr", content=self.wav, headers=self.audio_headers())
        self.assertEqual(first.status_code, 200)
        self.assertEqual(second.status_code, 200)
        self.assertEqual(third.status_code, 429)
        self.assertEqual(third.json()["error"]["code"], "E_RATE")

    def test_pcm_and_wav_helpers_roundtrip(self) -> None:
        pcm = audio.sine_pcm(0.25)
        info = audio.parse_wav(audio.wav_from_pcm(pcm))
        self.assertEqual(info.sample_rate, 16000)
        self.assertEqual(info.channels, 1)
        self.assertEqual(info.bits_per_sample, 16)
        self.assertAlmostEqual(info.duration_s, 0.25, places=3)
        stats = audio.pcm_stats(pcm)
        self.assertGreater(stats.peak, 4000)
        self.assertLessEqual(stats.peak, 4300)

    def test_wav_to_mp3_with_ffmpeg(self) -> None:
        if not shutil.which(self.cfg.ffmpeg_bin):
            self.skipTest("ffmpeg not available")
        mp3 = audio.wav_to_mp3(self.wav, self.cfg.ffmpeg_bin)
        self.assertGreater(len(mp3), 100)
        self.assertTrue(mp3.startswith(b"ID3") or mp3[0] == 0xFF)


if __name__ == "__main__":
    unittest.main()
