"""Public control-plane protocol helpers (M5 inbox/outbox file spool).

Only the public contract is used here:

* requests are single UTF-8/LF JSON lines appended to ``inbox.jsonl``
* replies are single JSON lines appended to ``outbox.jsonl``
* a reply correlates by ``request_id`` and ``command``, carries a positive
  ``sequence``, a non-decreasing ``frame_index`` and the memory ``generation``
* the reply ``payload`` is a JSON document that is read in a second stage
"""

from __future__ import annotations

import json
import os
import time
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional

DEFAULT_PING_TIMEOUT_S = 30.0
DEFAULT_REPLY_TIMEOUT_S = 5.0
DEFAULT_ARTIFACT_TIMEOUT_S = 5.0


class ProtocolError(Exception):
    """Raised when the public contract is violated by peer or client."""


def dumps_line(obj: Dict[str, Any]) -> str:
    """Serializes one object as a single JSON line (no trailing newline)."""
    return json.dumps(obj, ensure_ascii=False, separators=(",", ":"), sort_keys=False)


def loads_line(line: str) -> Dict[str, Any]:
    """Parses one JSON line into a mapping."""
    text = line.strip()
    if not text:
        raise ProtocolError("empty JSON line")
    try:
        value = json.loads(text)
    except json.JSONDecodeError as exc:
        raise ProtocolError(f"invalid JSON line: {exc}") from exc
    if not isinstance(value, dict):
        raise ProtocolError("JSON line is not an object")
    return value


def build_request(
    request_id: str,
    command: str,
    payload: str,
    *,
    generation: int = 0,
    sequence: int = 0,
    frame_index: int = 0,
) -> Dict[str, Any]:
    """Builds the public request envelope."""
    return {
        "request_id": request_id,
        "command": command,
        "sequence": sequence,
        "frame_index": frame_index,
        "generation": generation,
        "is_reply": False,
        "status": "ok",
        "status_detail": "",
        "payload": payload,
    }


def parse_inner_payload(reply: Dict[str, Any]) -> Dict[str, Any]:
    """Reads the reply payload as JSON (second stage of the two-stage read)."""
    raw = reply.get("payload")
    if not isinstance(raw, str) or not raw:
        raise ProtocolError(f"reply {reply.get('request_id')!r} has no payload text")
    try:
        value = json.loads(raw)
    except json.JSONDecodeError as exc:
        raise ProtocolError(f"reply {reply.get('request_id')!r} payload is not JSON: {exc}") from exc
    if not isinstance(value, dict):
        raise ProtocolError(f"reply {reply.get('request_id')!r} payload is not a JSON object")
    return value


@dataclass
class ReplyAudit:
    """Running audit state of the observed reply series."""

    last_sequence: int = 0
    last_frame_index: int = 0
    seen_request_ids: List[str] = field(default_factory=list)
    violations: List[str] = field(default_factory=list)

    def audit(self, reply: Dict[str, Any], request_id: str, command: str) -> None:
        if reply.get("is_reply") is not True:
            self.violations.append(f"{request_id}: is_reply is not true")
        if reply.get("request_id") != request_id:
            self.violations.append(
                f"{request_id}: reply request_id {reply.get('request_id')!r} does not correlate"
            )
        if reply.get("command") != command:
            self.violations.append(
                f"{request_id}: reply command {reply.get('command')!r} does not match {command!r}"
            )
        sequence = reply.get("sequence")
        if not isinstance(sequence, int) or sequence <= 0:
            self.violations.append(f"{request_id}: reply sequence is not positive")
        elif sequence <= self.last_sequence:
            self.violations.append(f"{request_id}: reply sequence {sequence} is not increasing")
        else:
            self.last_sequence = sequence
        frame_index = reply.get("frame_index")
        if not isinstance(frame_index, int):
            self.violations.append(f"{request_id}: reply frame_index is not an integer")
        elif frame_index < self.last_frame_index:
            self.violations.append(
                f"{request_id}: reply frame_index {frame_index} decreased from {self.last_frame_index}"
            )
        else:
            self.last_frame_index = frame_index
        if reply.get("request_id") in self.seen_request_ids:
            self.violations.append(f"{request_id}: duplicate reply correlation")
        else:
            self.seen_request_ids.append(str(reply.get("request_id")))


class SpoolClient:
    """Single writer client of the public file spool.

    The client appends complete JSON lines to ``inbox.jsonl`` and follows
    ``outbox.jsonl`` by byte position.  A trailing partial line is kept until
    a line feed arrives; it is never removed from the evidence spool.
    """

    def __init__(
        self,
        inbox_path: str,
        outbox_path: str,
        *,
        poll_interval_s: float = 0.02,
    ) -> None:
        self.inbox_path = os.path.abspath(inbox_path)
        self.outbox_path = os.path.abspath(outbox_path)
        self.poll_interval_s = poll_interval_s
        self._outbox_offset = 0
        self._pending = ""
        self._audit = ReplyAudit()
        self.replies: List[Dict[str, Any]] = []

    @property
    def audit(self) -> ReplyAudit:
        return self._audit

    def send(self, request: Dict[str, Any]) -> None:
        """Appends one complete request line to the inbox."""
        line = dumps_line(request) + "\n"
        with open(self.inbox_path, "a", encoding="utf-8", newline="") as handle:
            handle.write(line)
            handle.flush()
            os.fsync(handle.fileno())

    def _read_new_lines(self) -> List[str]:
        if not os.path.exists(self.outbox_path):
            return []
        size = os.path.getsize(self.outbox_path)
        if size < self._outbox_offset:
            self._outbox_offset = 0
            self._pending = ""
        if size == self._outbox_offset:
            return []
        with open(self.outbox_path, "rb") as handle:
            handle.seek(self._outbox_offset)
            chunk = handle.read(size - self._outbox_offset)
        self._outbox_offset += len(chunk)
        text = self._pending + chunk.decode("utf-8", errors="replace")
        self._pending = ""
        parts = text.split("\n")
        if parts and parts[-1] != "":
            self._pending = parts.pop()
        return [part for part in parts if part.strip()]

    def poll(self) -> List[Dict[str, Any]]:
        """Reads and returns every complete reply line appended so far."""
        out: List[Dict[str, Any]] = []
        for line in self._read_new_lines():
            reply = loads_line(line)
            self.replies.append(reply)
            out.append(reply)
        return out

    def wait_for_reply(
        self,
        request_id: str,
        command: str,
        *,
        timeout_s: float = DEFAULT_REPLY_TIMEOUT_S,
    ) -> Optional[Dict[str, Any]]:
        """Waits for the correlated reply.

        Returns ``None`` on timeout.  A timeout is never retried: the caller
        closes the attempt.
        """
        deadline = time.monotonic() + timeout_s
        while True:
            for reply in self.poll():
                if reply.get("request_id") == request_id and reply.get("command") == command:
                    self._audit.audit(reply, request_id, command)
                    return reply
            if time.monotonic() >= deadline:
                return None
            time.sleep(self.poll_interval_s)

    def await_artifact(
        self,
        path: str,
        *,
        timeout_s: float = DEFAULT_ARTIFACT_TIMEOUT_S,
    ) -> bool:
        """Waits until an artifact file exists and is non-empty."""
        deadline = time.monotonic() + timeout_s
        while True:
            if os.path.isfile(path) and os.path.getsize(path) > 0:
                return True
            if time.monotonic() >= deadline:
                return False
            time.sleep(self.poll_interval_s)
