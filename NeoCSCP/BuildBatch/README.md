# NeoCSCP/BuildBatch

The single entry point of the build pipeline of the NeoCSCP macOS apps.

```
NeoCSCP/BuildBatch/build
```

With no argument at all the whole pipeline runs unattended, over the whole
target set of the checkout (the `vc++2017/*.vcxproj` files, 132 targets):

1. **the generation** (pass 1): the generated artifacts of every target (the
   plain machine config, the device set of the machine, the build manifest)
   are derived mechanically from the sources of truth of the checkout.  The
   ledger of the stage is `generation/generation-ledger.{jsonl,txt}` and
   `generation/generation-summary.json` of the run directory.  A machine that
   cannot be generated is recorded with its reason; the silent fallback to
   the legacy config is abolished, so a failure is never a quiet
   substitution.
2. **the precheck**: the frontend of every machine is compiled in the
   environment of that machine and the compile errors are reported.  The
   outputs of the stage go to the fixed place
   `NeoCSCP/BuildBatch/works/{platform}_{stamp}/precheck/`
   (`precheck-ledger.{jsonl,txt}`, `precheck-summary.json`, `logs/`, `obj/`).
3. **the build** (pass 2): the app bundle of every machine.
4. **the ledgers** of the run: `ledger.jsonl`, `ledger.txt` and
   `summary.json` of the run directory.

No step waits for a human: there is no interactive input and no manual glue.
A failed machine is recorded with its reason and never stops the run.

## the options

```
--machine <name>   a machine of the run (repeatable)
--all              every machine of the canonical list (the 122 emulators of
                   readme.txt)
--all-targets      every build target of the checkout (the vcxproj set); this
                   is the default when no machine is selected
--out-dir <dir>    the run directory (default:
                   NeoCSCP/BuildBatch/{platform}_{yyyymmdd_hhmmss})
--works-dir <dir>  the work directory of the precheck (default:
                   NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd_hhmmss})
--release          zip the built apps, write the sha256 checksum list and
                   the draft release note
--skip-generation  do not run the generation stage
--skip-precheck    do not run the frontend precheck stage
--skip-build       do not run the build stage
--no-sign          do not sign the bundles
--no-launcher      do not install the resident-app launcher
--reuse-objects    reuse the object files of a previous run
```

## the artifacts of a run

```
NeoCSCP/BuildBatch/{platform}_{stamp}/
  generation/generation-ledger.jsonl   the ledger of the generation stage
  generation/generation-ledger.txt
  generation/generation-summary.json
  machines/{machine}/{machine}.app     the built bundle
  machines/{machine}/logs/             the compile logs of the machine
  machines/{machine}/manifest.json     the build record of the machine
  ledger.jsonl                         the machine readable ledger (appended)
  ledger.txt                           the human readable ledger (appended)
  summary.json                         the summary of the run (all the stages)
  release/                             (with --release) zips, checksums, note

NeoCSCP/BuildBatch/works/{platform}_{stamp}/
  artifacts/{machine}/                 the generated artifacts of the stage 1
  precheck/precheck-ledger.jsonl       the ledger of the precheck stage
  precheck/precheck-ledger.txt
  precheck/precheck-summary.json
  precheck/logs/{machine}.log          the compiler output of the machine
  precheck/obj/{machine}/*.o           the object files of the machine
```

The ledgers are appended after every machine, so an interrupted run keeps the
machines that are already done, and a failed machine never stops the run.

The resident app `NeoCSCP/x1turbo.app` is never written by this driver: every
artifact goes into the run directory, and the driver refuses to build into a
directory that already holds a bundle.

The source composition and the preprocessor definitions of every machine are
derived mechanically from `vc++2017/{machine}.vcxproj` and `src/vm/{machine}`
(`tools/neocscp/machine_plan.py`); no machine name is written into the tools.
