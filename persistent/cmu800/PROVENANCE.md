# CMU-800 software synthesizer and rhythm samples (TEM-0347)

Source: https://github.com/kuran-kuran/CommonSourceCodeProject
Pinned revision: 4b916cc842bbfb0d810a9b2b93e238c3b79b8b51 (1.0.0-beta8h).

Synthesizer: kuran_kuran (@kuran_kuran). Eight src/vm/cmu800* files and
CMU800 wiring in existing machine drivers, resource scripts and projects.
Permission to import granted by the author on X on 2026-12-11; the boss
holds the thread screenshots. Imported by boss instruction, TEM-0347.
The Mac import normalizes mixed-case include spelling only; audio logic
is kuran's implementation. Existing local removal of SD extensions is kept.

Seven rhythm WAVs: ぼや / boyahina (@boyahina), synthesized waveforms.
Permission to use granted by the author on X on 2026-12-11; the boss holds
the thread screenshots. Source release asset: v1.0.0-beta8h.zip,
SHA-256 cb47ce94e60a59d523d407150b068e58787e49b550d0af1a6bf5368b8ad4ed20.
WAV contents are unmodified. The upstream readme.txt also credits ぼや.
No claim of an additional general license is made by this permission record.

Mac packaging (TEM-0382): this directory is the source of truth.
Builds that compile cmu800.cpp install these assets in Contents/Resources/cmu800.
At VM initialization, Mac tries <machine home>/<filename>, then the bundle.
Use mono PCM WAV (8-bit or 16-bit, standard 16-byte fmt chunk, authored at 48 kHz). Invalid or
absent overrides fall back to the bundled WAV; absent samples remain silent.
CMU800User.wav may be placed in the machine home and is not supplied.
ROM and other media paths, and the non-Mac loader, are unchanged.

Full source hashes, import ledger, permission ledger, and validation evidence:
MewMew/Staging/TEM-0347 (handoff to TEM-0341).
