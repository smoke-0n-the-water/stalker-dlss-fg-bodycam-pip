# Slop-Ray Engine installer and uninstaller

Plain-text PowerShell (Windows PowerShell 5.1, built into Windows) behind
double-click `.bat` files. No admin rights, no downloads, nothing written
outside the player's GAMMA folder.

## For players

**Install:** double-click one of the three in the pack folder: `INSTALL - Standard (no DLSS 5).bat`,
`INSTALL - DLSS 5 (NVIDIA RTX).bat` or `INSTALL - AMD.bat` (FSR; asks about DLSS 5 for AMD).
It finds GAMMA, checks everything, shows what it will do, and asks once.
Nothing is changed before you answer Y. The first lines show the pack
version and the installer's SHA-256 (the release notes list the same, so you
can tell an old zip from the current one).

**More than one GAMMA, or the wrong one found?** The installer lists every
install it finds and asks which one. Wrong one? Type F at
"Right folder?" and paste the folder that has `Anomaly` and
`GAMMA` in it (or either of those two). Anomaly and the GAMMA (MO2) folder in
different places also works: give it the GAMMA folder, MO2's own game path
leads to Anomaly.

**Pack check:** if the pack has `pack-manifest.json`, every file in it is
checked against its SHA-256 before anything else. A missing or damaged file
(a cut-off download) stops the installer with "re-download the full pack" and
the first file names; nothing is changed. Packs without a manifest are not
checked (a note says so).

**Windows setting it only reads:** Hardware-accelerated GPU scheduling (HAGS,
`HwSchMode`). Off or unavailable: a warning with the Windows path to turn it on,
nothing is changed. If both Atmospherics RC7 and RC8 are ticked it warns and
names both; no Atmospherics mod is ever unticked.

**Before installing it warns about** things only you can decide on, and
changes none of them: mods with old bodycam/PiP shaders (`svp_*`), night
vision mods other than Beef's / Better Beef's, and loose shader files in
`Anomaly\gamedata\shaders`. One exception: when G.A.M.M.A.'s
`453- Items Model Drop` and another mod define the same Model Drop sections
(the game stops at start), 453 is unticked; the uninstaller ticks it again.

**OptiScaler leftovers:** every run moves OptiScaler files left in
`Anomaly\bin` by another setup (also one you installed yourself) to
`.slopray\recovery`, and lists them before it asks. What this run installs or
an earlier Slop-Ray install put in stays, and so do log files.

**Uninstall:** double-click `UNINSTALL - Slop-Ray Engine.bat`. The installer
puts a copy in your GAMMA folder, so you don't need the pack any more. It
shows what it will put back and asks once. It also moves OptiScaler files left in
`Anomaly\bin` (also from an OptiScaler you installed yourself) to
`.slopray\recovery`, even when Slop-Ray is not installed: OptiScaler's own remove
script leaves some behind, and they break the game.

**Free the disk space afterwards (optional):** after an uninstall that said
`UNINSTALLED - your GAMMA install is back as it was`, double-click
`CLEAN UP BACKUPS - Slop-Ray Engine.bat`. It only deletes backup copies of
files that are already back in place, and asks first.

Close the game and MO2 before any of them.

**Something stopped half-way** (power cut, closed window)? Run the same
`.bat` again. An unfinished install is undone first. An unfinished uninstall
carries on.

Your settings files: the installer sets MSAA off, VSync off, the upscaler and
frame gen once, on the first install. If you change them later, a re-run or
the uninstaller leaves your choice alone.

## How your files are kept safe

Everything lives in one folder inside your GAMMA folder: `.slopray`.

| Folder / file | What it is |
|---|---|
| `record.json` | What every touched file looked like before Slop-Ray, its SHA-256, and what Slop-Ray put there. |
| `backup\` | Your original files, at the same paths as in the game folder. |
| `recovery\<run>\` | Files you changed after install, moved here instead of being deleted or overwritten. |
| `runs\<run>\journal.jsonl` | Every step a run took, written before the step, so a stopped run can be undone. |
| `logs\` | A full log of every install and uninstall, plus each uninstall's report. |
| `tool\` | The uninstaller itself. |

**Installing a file** (`Install-OwnedFile` in `SlopRay.psm1`):

1. The path is checked: it must stay inside the GAMMA folder, with no `..`,
   and no link or junction anywhere below the GAMMA folder.
2. If a file of yours is there, it is **moved** into `backup\` (never copied
   over, never deleted). The first backup of a path is kept forever, so an
   update never mistakes an older Slop-Ray file for your original.
3. The new file is copied next to its target, checked by SHA-256, then
   renamed into place.
4. A file that changed since Slop-Ray wrote it goes to `recovery\`.

**Uninstalling a file** compares three hashes: your original, what Slop-Ray
installed, and what is on disk now.

| Case | What it means | What happens |
|---|---|---|
| A | We replaced your file and nobody changed it since | your original is copied back from `backup\` (checked by hash) |
| B | We replaced your file and you changed it since | left as is, reported; your original stays in `backup\` |
| C | We added the file, unchanged | removed |
| D | We added the file, you changed it | moved to `recovery\` |
| E | Your original backup is missing or damaged | left as is, reported |
| U | An older pack replaced it and never saved your original | left as is, reported (GAMMA's launcher update restores GAMMA's own files) |

**When in doubt, your file is kept.** A file is only removed when its hash
proves it is exactly what Slop-Ray wrote.

**MO2 and user.ltx** are changed per line, not per file. Each line Slop-Ray
set is recorded with its value before and after. The uninstaller puts a line
back only if it still holds Slop-Ray's value, so your later mod-order changes,
new mods and settings are kept. Only the profile that was active at install is
touched. The launch entry is removed only if its title and exe path are still
the ones the installer wrote.

**Mod folders** are never deleted as a whole. Slop-Ray's files are removed one
by one, then a folder is removed only if it is empty.

**3DSS:** the installer never changes the `410- 3DSS for GAMMA` files. If
`GAMMA\3DSS_backup` exists (left by v0.5.0-dev's 5.02 merge), the uninstaller
puts it back as 410, but only if the current 410 is that merge
(`z_3dss_lens_hider.script`) and the backup is 4.17 (`lewd_lens_hider.script`).
The merged folder is moved to `recovery\`, not deleted.

**Older packs (before this installer):** they left `.old` files and no record.
The first run of this installer takes them over. A file is recognised as an
older Slop-Ray file only by its SHA-256 being in `catalogue.json`, never by its
name. Its `.old` becomes the original in `backup\`. Old Slop-Ray mod folders
are removed file by file. Any file in them that can't be proven ours goes to
`recovery\`. Outside our own mod folders, a catalogued file is kept in
`backup\`, never deleted, because GAMMA may ship the very same file (VC
runtimes, `nvngx_dlss.dll`).

**One install record per GAMMA folder.** The record stores the folder path and
the drive's serial number. A `.slopray` folder copied along with the game to
another place is refused.

**Anomaly and MO2 in different folders** (e.g. `E:\Anomaly` + `E:\GAMMA\GAMMA RC3`):
the record keeps the same logical paths (`Anomaly\...`, `GAMMA\...`) and names
both real folders; `.slopray` and the uninstaller then sit in the Anomaly folder.

**The final check** re-hashes every file this run placed (not files from an
earlier run that this one did not touch), names any that are missing or
different, and looks again after 2 seconds before giving up and undoing the run.

## Switches

`install.ps1`: `-DryRun` (show the plan, change nothing), `-Dlss5`, `-Amd`, `-AmdDlss5` (with `-Amd`: STEP 8, without asking),
`-GamePath "<folder>"` (the folder with Anomaly + GAMMA, or either of them),
`-AskPath` (don't search, ask), `-Yes` (don't ask; more than one install
found is then an error), `-GpuName` (testing).
`uninstall.ps1`: `-DryRun`, `-GamePath`, `-Yes`. `cleanup_backups.ps1`:
`-GamePath`, `-Yes`.

## Building a pack

Copy into `Installer files` in the pack: `install.ps1`, `uninstall.ps1`, `cleanup_backups.ps1`,
`SlopRay.psm1`, `catalogue.json` and the CLEAN UP `.bat`. In the pack root, next to the `STEP` folders:
the three INSTALL `.bat` files and UNINSTALL. Last, write the pack check list (run it after the pack folder is final):
`python -I installer/tools/build_pack_manifest.py "<pack folder>"` makes `pack-manifest.json` in `Installer files`. STEP 6 holds OptiScaler F5 0.1.38, STEP 8 DLSS 5 for AMD (Mochi zip, the official Python embeddable zip and `linux-model-tools`: the installer builds the model with them). After a release, rebuild the catalogue so the next
version recognises its files:

```bash
python -I installer/tools/build_catalogue.py "C:\Users\Walter\Tools" installer/catalogue.json
```

It reads every `*Full Pack*.zip` and `*UPDATE*.zip` under `share_pack_*` that
the catalogue doesn't list yet, and only ever adds: old `share_pack_*` folders
can be deleted after a run without losing their hashes.

## Tests

```bash
powershell -NoProfile -ExecutionPolicy Bypass -File installer/tests/run.ps1
```

They build fake GAMMA folders under `%TEMP%` whose names contain spaces,
brackets, `&`, `!`, `%` and a non-ASCII letter. Every run gets `-GamePath` to
its own fake folder, so a real install is never touched. `-Only S7` runs one
scenario. `-Keep` keeps the folders. Set `SR_TEST_VERBOSE=1` to see the
installer output.

| Scenario | Checks |
|---|---|
| S0 | dry run changes nothing, makes no `.slopray` |
| S1 | fresh install: originals in backup, no `.old`, mods ticked and ordered, other profile untouched, no unrelated file changed |
| S2 | install over an existing setup with ReShade's `dxgi.dll`: left alone, then a clean uninstall |
| S3 | upgrade from an older pack: `.old` adopted as the original, old mod removed, uninstall restores the true original modlist, ini and user.ltx |
| S4 | installer run twice: second run changes nothing, keeps the player's setting, no extra backups |
| S5 | install killed half-way: next run undoes it exactly, then installs |
| S6 | install failing at 3 points (engine files, after the modlist edit, after every settings edit): undone exactly |
| S7 | normal uninstall: everything back; S15 second uninstall does nothing; cleanup; reinstall after cleanup |
| S8 | player changed files after install: cases B and D, own setting kept, cleanup refuses |
| S9 / S10 | backup missing / damaged: case E, nothing overwritten, damaged backup not deleted |
| S11 | player re-ordered MO2 and added a mod: their order and lines kept, ours removed |
| S12 | custom files in 410 untouched; v0.5.0-dev `3DSS_backup` swapped back |
| S14 | uninstall killed half-way: next run finishes it |
| S16 | a mod zip that climbs out of its folder, and a junction in `Anomaly\bin`: both refused and undone |
| S17-S29 | game on a drive root, MSAA forced off every run, the SSS24 revert (see `tests\SSS_REVERT_TEST_PLAN.md`) |
| S30 | DLSS 5 install, OptiScaler files deleted by hand, plain re-run on RTX 50 and RTX 3060: no false "did not verify" |
| S31 | Anomaly and MO2 in different folders: refused with a clear message from the Anomaly folder alone, installed from the MO2 folder, re-run and uninstall back to the original |
| S32 | two installs found: listed and refused under `-Yes`; one found: used |
| S33 | Anomaly without G.A.M.M.A.: "install G.A.M.M.A. first", nothing written |
| S34 | Model Drop duplicate: 453 unticked and ticked again by uninstall; the same pair from other mods only warned |
| S36 | Standard / DLSS 5 / AMD: DLSS 5 without an RTX card stops cleanly, AMD gets FSR and no OptiScaler, uninstall removes OptiScaler |
| S91 | the pack's real layout (`Installer files`): install, pack check, uninstall |
| S92 | DLSS 5 for AMD: files placed and model checked; a wrong model falls back to plain FSR; uninstall removes it |
| S94 | An update takes out v0.8.0's OptiScaler for AMD (a failed update puts it back); an RTX player's OptiScaler stays |
| S97-S98 | The uninstaller moves leftover OptiScaler files to recovery, with or without an install; ReShade's `dxgi.dll` stays |
| S99 | The installer moves them too (dry run changes nothing, a failed install puts them back); the pack's own OptiScaler stays |
| S40-S42 | Atmospherics RC7 only, RC8 only, both ticked (warns, names both): the pack add-on ticked, no Atmospherics mod unticked, uninstall restores |
| S43 | pack check: a missing file, and a damaged engine file and zip, stop with "re-download the full pack" and change nothing |
| S44 / S45 | HAGS off or missing: warning with the Windows path (not an error); on: quiet |
| S35 | warnings for an old PiP mod, another NVG mod and a loose shader file; Beef's NVG and 3DSS not flagged; nothing changed |

Test hooks (only used by the tests): `SLOPRAY_TEST_NO_PROCESS_CHECK`,
`SLOPRAY_TEST_HAGS=0|1|2|missing` (pretend HwSchMode), `SLOPRAY_TEST_FAIL_AFTER=N`, `SLOPRAY_TEST_KILL_AFTER=N`,
`SLOPRAY_TEST_SEARCH_ONLY=<folder>;<folder>` (search only these, no drive scan).

## Known limits

- The two `.bat` files in the GAMMA folder stay after an uninstall. A batch
  file can't delete itself while it runs. Keeping it also lets you run it
  again.
- MO2 edits `meta.ini` inside mod folders on its own. If it did, re-running the
  installer or uninstalling moves MO2's version to `recovery\`.
- The Glossy Puddles add-on that v0.5.2-dev built for you has no hash in the
  catalogue (it is different for everyone), so the first run of this installer
  treats it as yours and keeps a copy in `backup\`.
- Tested on fake GAMMA folders and with the real v0.5.2-dev pack contents on a
  fake GAMMA folder. Not yet run on a real GAMMA install or with real MO2.
- Split layout across two drives: file backups work (a file move falls back to
  copy + delete), but the v0.5.0-dev 3DSS swap-back is skipped then (a folder
  can't be moved between drives). Not tested on two real drives.
- The Model Drop rule is built from one player's error message: which mod ships
  `items_model_drop_physc_mre.ltx` vs `_newfddaanim.ltx` is not confirmed.
