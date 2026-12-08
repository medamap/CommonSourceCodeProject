# NeoCSCP/BuildBatch

The single entry point of the build pipeline of the NeoCSCP macOS apps.

```
NeoCSCP/BuildBatch/build --platform mac --machine x1turbo
```

`--platform` is a **required** option: there is no implicit run over every
platform.  The platform identifiers are exactly these eight:

```
windows   mac   old-mac   android   ios   linux   wasm   rasppi-baremetal
```

Only the mac port builds in this driver today; the other identifiers are
accepted (the run is named after them) and the build stage reports them as
not buildable here.

With `--machine` (repeatable), `--all` (the 122 emulators of `readme.txt`) or
`--all-targets` (every `vc++2017/*.vcxproj` of the checkout) the run covers
the selected machines; without a selection the whole target set of the
checkout is built.

1. **the generation** (pass 1): the generated artifacts of every target (the
   plain machine config, the device set of the machine, the build manifest)
   are derived mechanically from the sources of truth of the checkout.  A
   machine that cannot be generated is recorded with its reason; the silent
   fallback to the legacy config is abolished, so a failure is never a quiet
   substitution.
2. **the precheck**: the frontend of every machine is compiled in the
   environment of that machine and the compile errors are reported.
3. **the build** (pass 2): the app bundle of every machine.
4. **the ledgers** of the run: `ledger.jsonl`, `ledger.txt` and
   `summary.json`.

No step waits for a human: there is no interactive input and no manual glue.
A failed machine is recorded with its reason and never stops the run.

## the options

```
--platform <id>    the platform of the run (REQUIRED); one of: windows, mac,
                   old-mac, android, ios, linux, wasm, rasppi-baremetal
--machine <name>   a machine of the run (repeatable)
--all              every machine of the canonical list (the 122 emulators of
                   readme.txt)
--all-targets      every build target of the checkout (the vcxproj set); this
                   is the default when no machine is selected
--out-dir <dir>    the artifact directory of the run (default:
                   NeoCSCP/BuildBatch/{platform}_{yyyymmdd})
--works-dir <dir>  the work directory of the run (default:
                   NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss})
--release          zip the artifact folder, write the sha256 checksum list and
                   the draft release note
--skip-generation  do not run the generation stage
--skip-precheck    do not run the frontend precheck stage
--skip-build       do not run the build stage
--no-sign          do not sign the bundles
--no-launcher      do not install the resident-app launcher
--reuse-objects    reuse the object files of a previous run
```

Two names are derived from the platform and the moment of a run, and every
name is lowercase:

  * the **artifact folder** is `{platform}_{yyyymmdd}` -- the date only, no
    time (TEM-0263);
  * the **work directory** is `works/{platform}_{yyyymmdd-hhmmss}` -- the date
    and the time are separated by a hyphen, so the runs of one day stay
    separated from each other.

## the layout of a run

The **artifact folder** holds the distribution artifacts and nothing else: the
`{machine}.app` bundles, directly inside it, and the `SHA256SUMS` of the
bundles.  The folder can therefore be zipped as it is, and the zip holds the
bundles and their checksum list.

```
NeoCSCP/BuildBatch/{platform}_{yyyymmdd}/
  x1turbo.app                     the built bundle of x1turbo
  pc8801ma.app                    the built bundle of pc8801ma
  mz700.app                       the built bundle of mz700
  SHA256SUMS                      the digest of every bundle of the folder
```

The artifact folder carries the DATE ONLY, so a rebuild of the same day and
the same platform lands in the SAME folder: the bundle of the machine is
replaced by the new build and `SHA256SUMS` is regenerated from the current
content of the folder.  A bundle of ANOTHER machine that is not part of the
build is left alone; what happens to it is decided by the auditor (the
decision is not the driver's).

Everything else lives in the **work directory** of the run: the generation
output, the ledgers, the precheck output and the per-machine intermediates.

```
NeoCSCP/BuildBatch/works/{platform}_{yyyymmdd-hhmmss}/
  generation/generation-ledger.jsonl   the ledger of the generation stage
  generation/generation-ledger.txt
  generation/generation-summary.json
  artifacts/{machine}/                 the generated artifacts of the stage 1
  precheck/precheck-ledger.jsonl       the ledger of the precheck stage
  precheck/precheck-ledger.txt
  precheck/precheck-summary.json
  precheck/logs/{machine}.log          the compiler output of the machine
  precheck/obj/{machine}/*.o           the object files of the machine
  machines/{machine}/bin/              the binaries of the machine
  machines/{machine}/slices/           the per-slice binaries
  machines/{machine}/obj/              the object files of the machine
  machines/{machine}/logs/             the compile logs of the machine
  machines/{machine}/manifest.json     the build record of the machine
  ledger.jsonl                         the machine readable ledger (appended)
  ledger.txt                           the human readable ledger (appended)
  summary.json                         the summary of the run (all the stages)
  release/RELEASE-NOTE-DRAFT.md        (with --release) the draft release note
```

The ledgers are appended after every machine, so an interrupted run keeps the
machines that are already done, and a failed machine never stops the run.

## the release

`--release` zips the **artifact folder** (not every bundle on its own) and
writes the zip next to the artifact folder:

```
NeoCSCP/BuildBatch/{platform}_{yyyymmdd}.zip    the zip of the bundles
NeoCSCP/BuildBatch/SHA256SUMS                   the checksum of the zip
NeoCSCP/BuildBatch/{platform}_{yyyymmdd}.SHA256SUMS  its per-run copy
```

There are two checksum lists, and they are not the same thing:

  * the `SHA256SUMS` INSIDE the artifact folder holds the digest of every
    bundle of the folder; it is regenerated from the content of the folder
    after every build, so a rebuild of the same day updates it;
  * the `SHA256SUMS` NEXT TO the artifact folder holds the digest of the zip
    of the release.

The checksum list of the release is written OUTSIDE the artifact folder, so
the artifact folder itself holds nothing but the bundles and their own
checksum list.

## the bundle and the one ini of a machine

The bundle is self-contained (TEM-0242): everything the app needs that is
decided at build time is inside it - the icon of the machine, the icons of
the overlay (`Contents/Resources/icons`), the font of the menu
(`Contents/Resources/font`) and the ini of the machine
(`Contents/Resources/{machine}.ini`).

The `config/` folder is abolished.  There is ONE ini per machine, the
`{machine}.ini` next to the bundle, and it holds the settings of the
emulator, the settings of the Mac shell (`[mac]`) and the `[home]` record:

```
NeoCSCP/x1turbo.ini          the ini of the standing app
NeoCSCP/x1turbo.app          the standing app (the same bundler)
```

The launcher (`datastore/neocscp_launcher.c`) passes that ONE file to the app
(as `--config` and as `--home-ini`).  It reads the ini next to the bundle
first; when there is none, it takes the copy inside the bundle and puts it
next to the bundle (or into the application support area of the app, when
the folder of the bundle is not writable).  The only files that may live
outside a bundle are that ini and the media files of the home (DISK, TAPE,
CD, ...); the runtime output (the log of the launcher) goes to the
application support area of the app, so a run never adds a file next to a
bundle.

The resident app `NeoCSCP/x1turbo.app` is never written by this driver: every
artifact goes into the artifact directory of the run.  The driver refuses to
build into a directory that holds something else than the `.app` bundles and
their `SHA256SUMS`; a bundle of the same machine that is already there is
replaced by the new build (TEM-0263).

The source composition and the preprocessor definitions of every machine are
derived mechanically from `vc++2017/{machine}.vcxproj` and `src/vm/{machine}`
(`tools/neocscp/machine_plan.py`); no machine name is written into the tools.

## the runs of the earlier layout

The runs of the earlier layout (for example `mac_20261204_213757`, and the
run `mac_20261205_162304` of the previous day) keep their old shape: they
are not moved and not deleted by the driver.  They are history; a new run
always uses the new layout.

The runs of 2026-12-06 (the final build, `mac_20261206-050256`,
`mac_20261206-050515`, `mac_20261206-050733` and the folder `mac_20261206`
that was assembled from them) keep their old shape as well: the new layout
(TEM-0263) applies from the next build onward, and the driver never rebuilds,
renames or regenerates them.
