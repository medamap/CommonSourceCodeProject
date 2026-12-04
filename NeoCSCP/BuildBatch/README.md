# NeoCSCP/BuildBatch

The build driver of the NeoCSCP macOS apps (TEM-0234).

```
NeoCSCP/BuildBatch/build --platform mac --machine x1turbo
NeoCSCP/BuildBatch/build --platform mac --all
NeoCSCP/BuildBatch/build --platform mac --all --release
```

* `--machine <name>`  build one machine (repeatable).
* `--all`             build every machine of the canonical list (the 122
                      emulators of `readme.txt`).
* `--release`         zip the built apps, write the sha256 checksum list and
                      the draft release note.
* `--out-dir <dir>`   the run directory (default:
                      `NeoCSCP/BuildBatch/{platform}_{yyyymmdd_hhmmss}`).

The artifacts of a run:

```
machines/{machine}/{machine}.app   the built bundle
machines/{machine}/logs/           the compile logs of the machine
machines/{machine}/manifest.json   the build record of the machine
ledger.jsonl                       the machine readable ledger (appended)
ledger.txt                         the human readable ledger (appended)
summary.json                       the summary of the run
release/                           (with --release) zips, checksums, note
```

The ledger is appended after every machine, so an interrupted run keeps the
machines that are already done, and a failed machine never stops the run.

The resident app `NeoCSCP/x1turbo.app` is never written by this driver: every
artifact goes into the run directory, and the driver refuses to build into a
directory that already holds a bundle.

The source composition and the preprocessor definitions of every machine are
derived mechanically from `vc++2017/{machine}.vcxproj` and `src/vm/{machine}`
(`tools/neocscp/machine_plan.py`); no machine name is written into the tools.
