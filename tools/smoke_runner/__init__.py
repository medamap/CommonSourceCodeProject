"""Smoke test runner foundation for the M5 public control plane (TEM-0103).

The package implements the checkout-local runner base:

* ``protocol``  file-spool control-plane client (inbox/outbox, correlation)
* ``scenario``  scenario document loader and step model
* ``runner``    scenario execution, evidence collection, verdict aggregation
* ``evidence``  event log, manifest, hashing, result document
* ``png``       minimal PNG decoder and region comparison
* ``cli``       command line entry point

The runner uses only the public M5 control-plane interface (inbox.jsonl and
outbox.jsonl plus the artifacts those replies reference).  It never reads VM,
debugger or host internal state.
"""

__all__ = ["cli", "evidence", "png", "protocol", "runner", "scenario"]
