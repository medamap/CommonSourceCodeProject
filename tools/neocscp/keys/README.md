# TEM-0028 key artifacts

`generate_inventory.py` is an extract-only tool. It writes a new, atomic,
source-hashed dataset and refuses an existing target. The profile is explicitly
partial: Android source evidence only, with no invented Apple, bare-metal,
IME, gamepad, or accepted-all-platform semantics.

`trace_harness.cpp` compiles the new host abstraction against a fake legacy
sink whose `key_down(int,bool)`/`key_up(int)` seam is the observed core ABI.
