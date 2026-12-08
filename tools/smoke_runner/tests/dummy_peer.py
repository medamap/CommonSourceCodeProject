"""Dummy M5 control-plane peer used for round-trip verification.

The peer implements the public contract only: it consumes request lines from
``inbox.jsonl`` and appends correlated reply lines to ``outbox.jsonl``.  It
writes memory ``.bin`` plus ``.json`` sidecar artifacts and screen ``.png``
plus ``.json`` sidecar artifacts into the configured artifact directory.

The peer is test scaffolding.  It does not run a VM and it is not a product
path of the runner.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import time
import zlib
from typing import Any, Dict, List, Optional, Tuple

SCREEN_WIDTH = 160
SCREEN_HEIGHT = 100
SOURCE_WIDTH = 640
SOURCE_HEIGHT = 400

READY_RECT = (8, 8, 60, 24)
STATE_RECT = (8, 40, 60, 24)

COLOUR_READY = (32, 200, 64, 255)
COLOUR_IDLE = (96, 96, 96, 255)
COLOUR_ACK = (220, 170, 40, 255)
COLOUR_BACKGROUND = (0, 0, 0, 255)

MEMORY_PATTERN = bytes(range(64))
MEMORY_SHA256 = hashlib.sha256(MEMORY_PATTERN).hexdigest()


def encode_png(width: int, height: int, pixels: bytes) -> bytes:
    """Encodes RGBA8 pixels as a PNG byte string."""
    raw = bytearray()
    stride = width * 4
    for row in range(height):
        raw.append(0)
        raw.extend(pixels[row * stride:(row + 1) * stride])

    def chunk(tag: bytes, body: bytes) -> bytes:
        return (
            struct.pack(">I", len(body))
            + tag
            + body
            + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)
        )

    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )


def render_screen(acked: bool) -> bytes:
    """Renders the deterministic guest screen used by the dummy peer."""
    pixels = bytearray(COLOUR_BACKGROUND * (SCREEN_WIDTH * SCREEN_HEIGHT))

    def fill(rect: Tuple[int, int, int, int], colour: Tuple[int, int, int, int]) -> None:
        x, y, width, height = rect
        for row in range(y, y + height):
            for col in range(x, x + width):
                offset = (row * SCREEN_WIDTH + col) * 4
                pixels[offset:offset + 4] = bytes(colour)

    fill(READY_RECT, COLOUR_READY)
    fill(STATE_RECT, COLOUR_ACK if acked else COLOUR_IDLE)
    return encode_png(SCREEN_WIDTH, SCREEN_HEIGHT, bytes(pixels))


def _parse_payload(payload: str) -> Dict[str, str]:
    params: Dict[str, str] = {}
    for token in payload.split():
        if "=" not in token:
            continue
        key, _, value = token.partition("=")
        params[key.strip().lower()] = value.strip()
    return params


class DummyPeer:
    """Answers the public commands of the M5 contract."""

    def __init__(self, inbox_path: str, outbox_path: str, artifact_dir: str) -> None:
        self.inbox_path = inbox_path
        self.outbox_path = outbox_path
        self.artifact_dir = artifact_dir
        self.sequence = 0
        self.frame_index = 0
        self.memory_generation = 1
        self.reset_count = 0
        self.key_pressed = False
        self.frame_sequence = 0

    def _next_frame(self) -> int:
        self.frame_index += 1
        return self.frame_index

    def _write_reply(self, request: Dict[str, Any], inner: Dict[str, Any], status: str = "ok") -> None:
        self.sequence += 1
        reply = {
            "request_id": request.get("request_id", ""),
            "command": request.get("command", ""),
            "sequence": self.sequence,
            "frame_index": self._next_frame(),
            "generation": self.memory_generation,
            "is_reply": True,
            "status": status,
            "status_detail": "",
            "payload": json.dumps(inner, ensure_ascii=False, separators=(",", ":")),
        }
        with open(self.outbox_path, "a", encoding="utf-8", newline="") as handle:
            handle.write(json.dumps(reply, ensure_ascii=False, separators=(",", ":")) + "\n")
            handle.flush()
            os.fsync(handle.fileno())

    def _write_artifact(self, stem: str, suffix: str, data: bytes, sidecar: Dict[str, Any]) -> None:
        os.makedirs(self.artifact_dir, exist_ok=True)
        binary_path = os.path.join(self.artifact_dir, stem + suffix)
        with open(binary_path, "wb") as handle:
            handle.write(data)
        sidecar_record = dict(sidecar)
        sidecar_record.setdefault("sha256", hashlib.sha256(data).hexdigest())
        sidecar_record.setdefault("byte_count", len(data))
        with open(os.path.join(self.artifact_dir, stem + ".json"), "w", encoding="utf-8", newline="") as handle:
            handle.write(json.dumps(sidecar_record, ensure_ascii=False, indent=2) + "\n")

    def handle(self, request: Dict[str, Any]) -> None:
        command = str(request.get("command", ""))
        params = _parse_payload(str(request.get("payload", "")))
        if command == "cp.ping":
            self._write_reply(
                request,
                {
                    "pong": True,
                    "transport": "file_spool",
                    "frame_index": self.frame_index + 1,
                    "sequence": self.sequence + 1,
                },
            )
        elif command == "cp.capabilities":
            self._write_reply(
                request,
                {
                    "transport": "file_spool",
                    "sync_discipline": "contract",
                    "commands": [
                        "cp.ping",
                        "cp.capabilities",
                        "control.reset",
                        "control.key",
                        "observe.memory",
                        "observe.screenshot",
                    ],
                },
            )
        elif command == "control.reset":
            kind = params.get("kind", "hard")
            if kind != "hard":
                self._write_reply(
                    request,
                    {"status": "error", "error": {"code": "invalid_argument", "detail": "unsupported reset kind"}},
                    status="invalid_argument",
                )
                return
            self.reset_count += 1
            self.memory_generation += 1
            self.key_pressed = False
            self._write_reply(
                request,
                {
                    "status": "ok",
                    "reset_kind": "hard",
                    "reset_count": self.reset_count,
                    "memory_generation": self.memory_generation,
                },
            )
        elif command == "control.key":
            action = params.get("action", "tap")
            key = params.get("key", "")
            hold_frames = int(params.get("hold_frames", "0") or 0)
            legacy_vk = 65 if key.upper().endswith("VK_A") else 0
            self.key_pressed = True
            self._write_reply(
                request,
                {
                    "status": "ok",
                    "action": action,
                    "virtual_key": "Keyboard.Legacy." + key if key else "",
                    "legacy_vk": legacy_vk,
                    "repeat": False,
                    "hold_frames": hold_frames,
                    "key_pressed": True,
                    "released_count": 0,
                    "frame_index": self.frame_index + 1,
                },
            )
        elif command == "observe.memory":
            self._write_memory(request, params)
        elif command == "observe.screenshot":
            self._write_screenshot(request, params)
        else:
            self._write_reply(
                request,
                {"status": "error", "error": {"code": "invalid_argument", "detail": f"unknown command {command}"}},
                status="invalid_argument",
            )

    def _write_memory(self, request: Dict[str, Any], params: Dict[str, str]) -> None:
        stem = params.get("artifact", request.get("request_id", "memory"))
        data = MEMORY_PATTERN
        sidecar = {
            "command": "observe.memory",
            "request_id": request.get("request_id", ""),
            "device": params.get("device", ""),
            "target": params.get("target", ""),
            "offset": int(params.get("offset", "0") or 0),
            "length": len(data),
            "generation": self.memory_generation,
            "path": stem + ".bin",
        }
        self._write_artifact(stem, ".bin", data, sidecar)
        self._write_reply(
            request,
            {
                "status": "ok",
                "source": "semantic_declaration",
                "semantic_declared": True,
                "fallback_used": False,
                "fallback_reason": None,
                "device_key": params.get("device", ""),
                "target_kind": "region",
                "target_key": params.get("target", ""),
                "resolved_target": "z80_0.memory.bus",
                "resolved_device_name": "z80_0",
                "generation": self.memory_generation,
                "offset_bytes": int(params.get("offset", "0") or 0),
                "logical_length_bytes": len(data),
                "byte_count": len(data),
                "sha256": MEMORY_SHA256,
                "valid_ranges": [{"offset": 0, "length": len(data)}],
                "data_base64": None,
                "data_ref": {
                    "path": stem + ".bin",
                    "sha256": MEMORY_SHA256,
                    "byte_count": len(data),
                },
                "sidecar_path": stem + ".json",
                "semantic": {
                    "device_type": "z80",
                    "meaning": "bus",
                    "endian": "little",
                    "read_effect": "none",
                    "axes_count": 0,
                    "fields_count": 0,
                },
                "error": None,
            },
        )

    def _write_screenshot(self, request: Dict[str, Any], params: Dict[str, str]) -> None:
        stem = params.get("artifact", request.get("request_id", "shot"))
        self.frame_sequence += 1
        png = render_screen(self.key_pressed)
        sidecar = {
            "command": "observe.screenshot",
            "request_id": request.get("request_id", ""),
            "scale": params.get("scale", "0.25"),
            "format": "png",
            "width": SCREEN_WIDTH,
            "height": SCREEN_HEIGHT,
            "source_width": SOURCE_WIDTH,
            "source_height": SOURCE_HEIGHT,
            "frame_sequence": self.frame_sequence,
            "frame_index": self.frame_index + 1,
            "path": stem + ".png",
        }
        self._write_artifact(stem, ".png", png, sidecar)
        self._write_reply(
            request,
            {
                "status": "ok",
                "scale": params.get("scale", "0.25"),
                "format": "png",
                "source_width": SOURCE_WIDTH,
                "source_height": SOURCE_HEIGHT,
                "width": SCREEN_WIDTH,
                "height": SCREEN_HEIGHT,
                "frame_sequence": self.frame_sequence,
                "frame_index": self.frame_index + 1,
                "byte_count": len(png),
                "sha256": hashlib.sha256(png).hexdigest(),
                "data_base64": None,
                "data_ref": {
                    "path": stem + ".png",
                    "sha256": hashlib.sha256(png).hexdigest(),
                    "byte_count": len(png),
                },
                "sidecar_path": stem + ".json",
                "error": None,
            },
        )

    def run(self) -> None:
        offset = 0
        pending = ""
        while True:
            if not os.path.exists(self.inbox_path):
                time.sleep(0.02)
                continue
            size = os.path.getsize(self.inbox_path)
            if size < offset:
                offset = 0
                pending = ""
            if size == offset:
                time.sleep(0.02)
                continue
            with open(self.inbox_path, "rb") as handle:
                handle.seek(offset)
                chunk = handle.read(size - offset)
            offset += len(chunk)
            text = pending + chunk.decode("utf-8", errors="replace")
            pending = ""
            parts = text.split("\n")
            if parts and parts[-1] != "":
                pending = parts.pop()
            for line in parts:
                if not line.strip():
                    continue
                request = json.loads(line)
                self.handle(request)


def emit_references(target_dir: str) -> List[str]:
    """Writes the deterministic comparison images used by the dummy peer."""
    os.makedirs(target_dir, exist_ok=True)
    written: List[str] = []
    for name, acked in (("ready-idle.png", False), ("ready-ack.png", True)):
        path = os.path.join(target_dir, name)
        with open(path, "wb") as handle:
            handle.write(render_screen(acked))
        written.append(path)
    return written


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(prog="dummy_peer")
    parser.add_argument("--inbox", required=True)
    parser.add_argument("--outbox", required=True)
    parser.add_argument("--artifact-dir", required=True)
    parser.add_argument("--emit-reference", default=None)
    args = parser.parse_args(argv)
    if args.emit_reference:
        for path in emit_references(args.emit_reference):
            print(path)
        return 0
    DummyPeer(args.inbox, args.outbox, args.artifact_dir).run()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
