"""Scenario document loader.

A scenario document is a JSON file that lists the arms, the observations and
the ordered steps of one smoke attempt.  The runner does not hard-code the
observations; the four accepted observations (boot, memory, input, screen)
are supplied by the scenario so that later scenario tickets can extend the
runner without touching it.
"""

from __future__ import annotations

import json
from dataclasses import dataclass, field
from typing import Any, Dict, List, Optional

SCENARIO_SCHEMA_VERSION = 1

VALID_OPERATIONS = ("ping", "capabilities", "reset", "memory", "shot", "tap", "raw")
VALID_ARTIFACT_KINDS = ("bin", "png", "none")


class ScenarioError(Exception):
    """Raised when a scenario document is not usable."""


def fill_placeholders(text: str, values: Dict[str, str]) -> str:
    """Replaces ``{name}`` placeholders that are known, leaving others intact."""
    for key, value in values.items():
        text = text.replace("{" + key + "}", value)
    return text


@dataclass
class Step:
    step_id: str
    observation: str
    operation: str
    command: str
    payload: str
    arms: List[str]
    timeout_s: float
    delay_s: float
    expect: Dict[str, Any]
    stem: Optional[str] = None
    artifact_kind: str = "none"
    artifact_stem: Optional[str] = None

    def request_stem(self, arm: str, index: int) -> str:
        """Returns the request identifier stem of the step inside one arm."""
        if self.stem:
            return self.stem.format(arm=arm, index=index)
        return f"{arm}-{self.observation}-{self.operation}-{index:03d}"

    def request_id(self, arm: str, index: int) -> str:
        return self.request_stem(arm, index)

    def resolved_payload(self, arm: str, stem: str) -> str:
        return fill_placeholders(self.payload, {"arm": arm, "stem": stem})


@dataclass
class Scenario:
    scenario_id: str
    machine: str
    observations: List[str]
    arms: List[str]
    steps: List[Step]
    profile_path: Optional[str] = None
    raw: Dict[str, Any] = field(default_factory=dict)

    def steps_for(self, arm: str) -> List[Step]:
        return [step for step in self.steps if arm in step.arms]


def _require(mapping: Dict[str, Any], key: str, where: str) -> Any:
    if key not in mapping:
        raise ScenarioError(f"{where}: missing required key {key!r}")
    return mapping[key]


def load_scenario(path: str) -> Scenario:
    """Loads and validates a scenario document."""
    with open(path, "r", encoding="utf-8") as handle:
        try:
            document = json.load(handle)
        except json.JSONDecodeError as exc:
            raise ScenarioError(f"{path}: invalid JSON: {exc}") from exc
    if not isinstance(document, dict):
        raise ScenarioError(f"{path}: scenario document must be a JSON object")
    version = document.get("schema_version", SCENARIO_SCHEMA_VERSION)
    if version != SCENARIO_SCHEMA_VERSION:
        raise ScenarioError(f"{path}: unsupported scenario schema_version {version}")

    scenario_id = str(_require(document, "scenario_id", path))
    machine = str(_require(document, "machine", path))
    observations = [str(item) for item in document.get("observations", [])]
    arm_names = [str(_require(arm, "name", f"{path} arms")) for arm in document.get("arms", [])]
    if not arm_names:
        raise ScenarioError(f"{path}: at least one arm is required")

    steps: List[Step] = []
    raw_steps = _require(document, "steps", path)
    if not isinstance(raw_steps, list) or not raw_steps:
        raise ScenarioError(f"{path}: steps must be a non-empty list")
    for index, raw_step in enumerate(raw_steps):
        where = f"{path} steps[{index}]"
        if not isinstance(raw_step, dict):
            raise ScenarioError(f"{where}: step must be an object")
        step_id = str(_require(raw_step, "id", where))
        observation = str(raw_step.get("observation", "boot"))
        if observations and observation not in observations:
            raise ScenarioError(f"{where}: observation {observation!r} is not declared")
        operation = str(raw_step.get("operation", "raw"))
        if operation not in VALID_OPERATIONS:
            raise ScenarioError(f"{where}: unknown operation {operation!r}")
        command = str(raw_step.get("command", ""))
        if not command:
            raise ScenarioError(f"{where}: command is required")
        payload = raw_step.get("payload", "")
        if not isinstance(payload, str):
            raise ScenarioError(f"{where}: payload must be a string")
        arms = [str(item) for item in raw_step.get("arms", arm_names)]
        for arm in arms:
            if arm not in arm_names:
                raise ScenarioError(f"{where}: unknown arm {arm!r}")
        timeout_s = float(raw_step.get("timeout_s", 5.0))
        expect = raw_step.get("expect", {})
        if not isinstance(expect, dict):
            raise ScenarioError(f"{where}: expect must be an object")
        artifact = raw_step.get("artifact", {})
        if artifact is None:
            artifact = {}
        if not isinstance(artifact, dict):
            raise ScenarioError(f"{where}: artifact must be an object")
        kind = str(artifact.get("kind", "none"))
        if kind not in VALID_ARTIFACT_KINDS:
            raise ScenarioError(f"{where}: unknown artifact kind {kind!r}")
        steps.append(
            Step(
                step_id=step_id,
                observation=observation,
                operation=operation,
                command=command,
                payload=payload,
                arms=arms,
                timeout_s=timeout_s,
                delay_s=float(raw_step.get("delay_s", 0.0)),
                expect=expect,
                stem=str(raw_step["stem"]) if "stem" in raw_step else None,
                artifact_kind=kind,
                artifact_stem=str(artifact["stem"]) if "stem" in artifact else None,
            )
        )

    return Scenario(
        scenario_id=scenario_id,
        machine=machine,
        observations=observations,
        arms=arm_names,
        steps=steps,
        profile_path=document.get("profile"),
        raw=document,
    )


def load_profile(path: str) -> Dict[str, Any]:
    """Loads the profile document (launch command, profile hashes, rectangles)."""
    with open(path, "r", encoding="utf-8") as handle:
        try:
            document = json.load(handle)
        except json.JSONDecodeError as exc:
            raise ScenarioError(f"{path}: invalid JSON: {exc}") from exc
    if not isinstance(document, dict):
        raise ScenarioError(f"{path}: profile document must be a JSON object")
    return document
