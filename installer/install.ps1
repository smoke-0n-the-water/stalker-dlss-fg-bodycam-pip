# ===========================================================================
#  1-click installer: GAMMA v0.8.2-hotfix (DX12 + frame gen + bodycam + PiP
#  scopes + DLSS/FSR)
#
#  PLAIN TEXT SCRIPT. Read it in Notepad first if you like. It:
#     1. finds your GAMMA folder and checks everything BEFORE changing anything
#     2. shows what it will do and asks once
#     3. copies the engine (DX11 + DX12) and verifies every copy by SHA-256.
#        Every file of yours it replaces is MOVED into <game folder>\.slopray\backup
#        first (never deleted, never overwritten). The first backup of a file
#        is kept forever, so updates never lose your real original.
#     4. unpacks the MO2 mods + the add-ons your mod list needs
#     5. ticks + orders them in your active MO2 profile and unticks
#        old/conflicting versions. Works with Screen Space Shaders 24 and 23.5
#     6. adds "Anomaly (DX12 + Frame Gen)" to MO2's launch dropdown
#     7. RTX 20/30/40 only: installs OptiScaler (STEP 6) with its built-in
#        frame gen unlock, so DLSS 2x/3x/4x shows up in the game menu. On every card,
#        OptiScaler files left by another setup are moved out of Anomaly\bin into .slopray\recovery
#     8. every run: MSAA off (the upscaler needs it). first install only: VSync off, upscaler on (DLSS on
#        RTX, FSR otherwise), frame gen on for RTX 40/50
#     9. moves the shader cache aside (not deleted)
#    10. puts "UNINSTALL - Slop-Ray Engine.bat" in your GAMMA folder
#  Everything it does is written to <game folder>\.slopray\record.json, so the
#  uninstaller can put your files back. If it fails or is stopped part-way,
#  it undoes what it did (or offers to on the next run).
#  Never touches the internet, never writes outside your STALKER folder
#  (except a temp folder for DLSS 5 on AMD, removed at the end).
#  Safe to run again.
#     -DryRun     show what would happen, change nothing
#     -Dlss5      also install DLSS 5 / Neural Rendering (STEP 6, stops without an RTX card)
#     -Amd        AMD Radeon: FSR defaults, no OptiScaler, even if an NVIDIA card is found
#     -AmdDlss5   with -Amd: also DLSS 5 on AMD (STEP 8, experimental). Without it the installer asks
#     -GamePath "D:\Games\S.T.A.L.K.E.R. GAMMA"   skip auto-detection (the folder
#                 with Anomaly + GAMMA in it, or either of those two)
#     -AskPath    don't search, ask for the folder
#     -Yes        don't ask, just do it
#     -GpuName "NVIDIA GeForce RTX 3060"   testing only: pretend this GPU
# ===========================================================================
[CmdletBinding()]
param(
    [string]$GamePath,
    [switch]$AskPath,
    [switch]$DryRun,
    [switch]$Dlss5,
    [switch]$Amd,
    [switch]$AmdDlss5,
    [switch]$Yes,
    [string]$GpuName
)

$ErrorActionPreference = 'Stop'
$tools = Split-Path -Parent $MyInvocation.MyCommand.Path
# in the pack the scripts sit in "Installer files", next to the STEP folders
$pack = $(if (Get-ChildItem -LiteralPath $tools -Directory -Filter 'STEP 1*') { $tools } else { Split-Path -Parent $tools })
Import-Module "$tools\SlopRay.psm1" -Force -DisableNameChecking
$PackVersion = 'v0.8.2-hotfix'
$OptiVersion = '0.1.38'      # the F5 version in STEP 6
$fail = 0
$todo = New-Object System.Collections.Generic.List[string]
$utf8 = New-Object System.Text.UTF8Encoding($false)   # MO2 files have no BOM
$logTmp = "$env:TEMP\slopray_install_$(Get-Date -Format 'yyyyMMdd_HHmmss').log"
try { Start-Transcript -LiteralPath $logTmp | Out-Null } catch { }

function Say  ($m) { Write-Host $m }
function Good ($m) { Write-Host "  [ok]   $m"   -ForegroundColor Green }
function Warn ($m) { Write-Host "  [note] $m"   -ForegroundColor Yellow }
function Bad  ($m) { Write-Host "  [STOP] $m"   -ForegroundColor Red; $script:fail++ }
function Head ($m) {
    Write-Host ""
    Write-Host ("-" * 70)
    Write-Host "  $m"
    Write-Host ("-" * 70)
}
function Pause-End ($code) {
    if ($script:tmp8) { try { [IO.Directory]::Delete($script:tmp8, $true) } catch { } }
    try { Stop-Transcript | Out-Null } catch { }
    if ($script:sr -and (Test-Path -LiteralPath $script:sr.Dir)) {
        try {
            [void][IO.Directory]::CreateDirectory("$($script:sr.Dir)\logs")
            Copy-Item -LiteralPath $logTmp "$($script:sr.Dir)\logs\" -Force
            Say "  log: $($script:sr.Dir)\logs\$(Split-Path $logTmp -Leaf)"
        } catch { }
    }
    if (-not $DryRun -and -not $Yes) { try { Read-Host "Press Enter to close" | Out-Null } catch { } }
    exit $code
}
function Confirm-Go ($q) {
    if ($Yes) { return $true }
    try { return ((Read-Host "$q (Y/N)") -match '^\s*(y|yes)\s*$') } catch { return $false }
}

Say ""
Say "==================================================================="
Say "  GAMMA $PackVersion installer (DX12 + Frame Gen + DLSS/FSR)"
# which pack build this is (players run old zips); the release notes list the same hash
Say "  install.ps1 $((Get-Item -LiteralPath $MyInvocation.MyCommand.Path).LastWriteTime.ToString('yyyy-MM-dd'))  SHA-256 $((Get-Sha $MyInvocation.MyCommand.Path).Substring(0, 12))"
if ($DryRun) { Say "  *** DRY RUN - nothing will be changed ***" }
Say "==================================================================="

# --- 1. nothing may be running ------------------------------------------
Head "Checking the game and MO2 are closed"
$busy = Get-BusyGameProcesses
if ($busy) {
    $names = $busy -join ', '
    if ($DryRun) { Warn "$names is open. Fine for -DryRun, close it before a real run." }
    else {
        Bad "Close these first, then run me again: $names"
        Say "(MO2 rewrites its mod list when it closes, so it must not be open.)"
        Pause-End 1
    }
} else { Good "closed" }

# --- 1b. CPU: both exes (DX12 and DX11-AVX) are built for AVX ---------------
Head "Checking CPU (the engine needs AVX)"
$avx = $null
try {
    Add-Type -MemberDefinition '[DllImport("kernel32.dll")] public static extern bool IsProcessorFeaturePresent(uint f);' -Name K -Namespace GammaCpu -ErrorAction Stop
    $avx = [GammaCpu.K]::IsProcessorFeaturePresent(39)   # PF_AVX_INSTRUCTIONS_AVAILABLE
} catch { }
if ($avx -eq $true) { Good "AVX supported" }
elseif ($avx -eq $false) {
    Warn "your CPU has NO AVX: neither Slop-Ray exe (DX12 + Frame Gen, DX11-AVX) will run on it."
    Warn "only G.A.M.M.A.'s own non-AVX DX11 entry works on this CPU. See README: HARD REQUIREMENT."
    $todo.Add("Your CPU has no AVX: Slop-Ray will not run on it. Use G.A.M.M.A.'s own non-AVX DX11 entry in MO2")
} else { Warn "could not check AVX - see README: HARD REQUIREMENT" }

# --- 2. find the game ----------------------------------------------------
Head "Finding your STALKER GAMMA folder"
try { $inst = Select-GammaInstall $GamePath $pack -Ask:$AskPath -NoPrompt:$Yes } catch { Bad $_.Exception.Message; Pause-End 1 }
# more than one G.A.M.M.A., or the wrong one found: pick it here, before anything is read or changed
if (-not ($GamePath -or $AskPath -or $Yes -or $DryRun)) {
    Say "  found: $(Show-GammaInstall $inst)"
    $a = $(try { Read-Host "Right folder? Press Enter for yes, or type F to choose another" } catch { '' })
    if ($a -match '^\s*f') { try { $inst = Select-GammaInstall '' $pack -Ask } catch { Bad $_.Exception.Message; Pause-End 1 } }
}
$root    = $inst.Home          # where .slopray and the uninstaller go
$anomaly = $inst.Anomaly
$gamma   = $inst.Mo2           # the G.A.M.M.A. MO2 folder
$modsDir = "$gamma\mods"
if ($inst.Split) {
    Good "found Anomaly:           $anomaly"
    Good "found G.A.M.M.A. (MO2):  $gamma"
} else { Good "found: $root" }

try { $sr = Open-SlopRay $inst "$tools\catalogue.json" } catch { Bad $_.Exception.Message; Pause-End 1 }
if ($sr.WasNew) { Good "no earlier Slop-Ray record (first install with this installer)" }
else { Good "Slop-Ray record found (last state: $($sr.Record.state))" }

# a run that was stopped part-way: undo it before anything else
if (-not $sr.WasNew -and $sr.Record.state -eq 'installing') {
    Head "The last install did not finish"
    Say "  It was stopped part-way. I can undo what it changed, so your files are"
    Say "  exactly as they were before it started. Then run me again."
    if ($DryRun) { Say "  (dry run: would offer to undo it)"; Pause-End 0 }
    if (-not (Confirm-Go "Undo the unfinished install now?")) { Say "  Nothing changed."; Pause-End 1 }
    $problems = Undo-Run $sr $sr.Record.runId
    if ($problems.Count) { foreach ($p in $problems) { Warn $p }; Bad "undo left $($problems.Count) thing(s) to check (above)" }
    else { Good "undone - your files are as they were. Run the installer again." }
    Pause-End $(if ($problems.Count) { 1 } else { 0 })
}
if (-not $sr.WasNew -and $sr.Record.state -eq 'uninstalling') {
    Bad "an uninstall did not finish. Run 'UNINSTALL - Slop-Ray Engine.bat' again first."
    Pause-End 1
}

# --- 2b. pack check ---------------------------------------------------------
# pack-manifest.json (written when the pack is built) lists every pack file and its SHA-256.
# A cut-off or damaged download is caught here, before anything else is read from the pack
# (a cut-off zip would otherwise stop the installer with a confusing error) and before
# anything is changed. (catalogue.json cannot do this: it only holds the hashes of PAST releases.)
Head "Checking the pack files"
$manifestFile = "$tools\pack-manifest.json"
if (-not (Test-Path -LiteralPath $manifestFile)) {
    Warn "this pack has no pack-manifest.json, so its files were not checked against a list."
} else {
    $manifest = (Get-Content -LiteralPath $manifestFile -Raw -Encoding UTF8 | ConvertFrom-Json).files.PSObject.Properties
    $packBad = @()
    foreach ($e in ($manifest | Sort-Object Name)) {
        $f = "$pack\$($e.Name.Replace('/', [string][char]92))"
        if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { $packBad += "$($e.Name) (missing)" }
        elseif ((Get-Sha $f) -ne $e.Value) { $packBad += "$($e.Name) (damaged)" }
    }
    if ($packBad.Count) {
        Bad "this pack is incomplete or damaged: $($packBad.Count) of $(@($manifest).Count) files are missing or different. Re-download the full pack and run me again. Nothing was changed."
        foreach ($n in ($packBad | Select-Object -First 5)) { Say "     $n" }
        if ($packBad.Count -gt 5) { Say "     ... and $($packBad.Count - 5) more" }
        if ($packBad | Where-Object { $_ -like '* (missing)' }) {
            Say "  Missing files are often skipped by Windows when the folder path is too long (a 'Destination Path Too Long' box while extracting)."
            Say "  Extract the zip to a short folder, for example C:\SlopRay, and run the installer from there."
        }
        Pause-End 1
    }
    Good "Pack check: every file is there and matches its checksum ($(@($manifest).Count) files)"
}

# --- 3. what gets copied -------------------------------------------------
# Nothing is written in this part: it only builds the list of changes.
# A path that is not safe (a link or junction inside the game folder) stops
# the installer here, before anything is changed.
function Get-PlanPath ($rel) {
    try { Resolve-Rel $sr $rel } catch { Bad "$($_.Exception.Message). Nothing was changed."; Pause-End 1 }
}
$place = New-Object System.Collections.Generic.List[object]   # @{ Rel; Src; Set }
function Add-Set ($label, $sourceDir, $destRel, $skip = @()) {
    if (-not (Test-Path -LiteralPath $sourceDir)) { Bad "$label is missing from this pack"; return }
    foreach ($f in Get-ChildItem -LiteralPath $sourceDir -Recurse -File) {
        $rel = $f.FullName.Substring($sourceDir.Length).TrimStart('\')
        if ($skip | Where-Object { $rel -like $_ }) { continue }
        $place.Add(@{ Rel = "$destRel\$rel"; Src = $f.FullName; Set = $label })
    }
}
function Step-Dir ($prefix) {
    Get-ChildItem -LiteralPath $pack -Directory | Where-Object { $_.Name -like "$prefix*" } | Select-Object -First 1
}

Head "Engine (DX11 + DX12 frame gen)"
$s1 = Step-Dir 'STEP 1'
$s7 = Step-Dir 'STEP 7'
if ($s1) {
    Add-Set "DX11 engine" "$($s1.FullName)\bin" "Anomaly\bin"
    Add-Set "gamedata archive" "$($s1.FullName)\db" "Anomaly\db"
} else { Bad "STEP 1 folder missing from this pack" }
if ($s7) { Add-Set "DX12 engine + frame gen" "$($s7.FullName)\bin" "Anomaly\bin" }
else     { Bad "STEP 7 folder missing from this pack" }
# an engine change needs a fresh shader cache
$engineChange = $false
foreach ($p in $place) {
    $d = Get-PlanPath $p.Rel
    if ($p.Rel -match '\.(exe|db0)$' -and (-not (Test-Path -LiteralPath $d) -or (Get-Sha $d) -ne (Get-Sha $p.Src))) { $engineChange = $true }
}
Good "$($place.Count) engine files to copy$(if ($engineChange) { '' } else { ' (engine already this version)' })"

# Renamed copies of the engine archive still load and win over the new one (player reports 2026-12-22).
$strays = Get-StrayArchives $sr
if ($strays.Count) {
    Head "Old copies of the engine archive"
    foreach ($d in $strays) { Warn "the game still loads '$d' and it overrides the new files: it will be moved to $($sr.Dir)\recovery" }
    $engineChange = $true        # shaders built with the old files in the way are wrong too
}

# Any other archive beside the engine's loads too and can override it. It may be a mod of yours, so only warn.
$otherDbs = @(Get-ChildItem -LiteralPath (Resolve-Rel $sr 'Anomaly\db\mods') -File -ErrorAction SilentlyContinue |
    Where-Object { $_.Extension -match '^\.x?db' -and $_.Name -notin '00_modded_exes_gamedata.db0', '000_shader_placeholder.db0' -and
                   (Get-Rel $sr $_.FullName) -notin $strays })
if ($otherDbs.Count) {
    Head "Other archives in Anomaly\db\mods"
    foreach ($f in $otherDbs) { Warn "'$($f.Name)' is not from this pack and the game loads it too. Not sure why it is there? Move it out of db\mods (left as it is)" }
}

# An engine from a pack before v0.7 means saves made on it: v0.7 changed offline A-Life, and a
# player who updated mid-save from v0.5 crashed after 10-15 min. The catalogue names the pack.
$oldEngine = $null
$catPath = "$tools\catalogue.json"
if (Test-Path -LiteralPath $catPath) {
    $catNames = (Get-Content -LiteralPath $catPath -Raw -Encoding UTF8 | ConvertFrom-Json).hashes
    foreach ($exe in 'AnomalyDX12.exe', 'AnomalyDX11AVX.exe') {
        $live = "$anomaly\bin\$exe"
        if (-not (Test-Path -LiteralPath $live)) { continue }
        $prop = $catNames.PSObject.Properties[(Get-Sha $live)]
        $from = $(if ($prop) { [string]$prop.Value } else { '' })
        if ($from -match '^(GAMMA (v0\.[0-6](?:\.\d+)?(?:-dev)?|Bodycam [\d.]+))\b') { $oldEngine = $Matches[1]; break }
    }
}
if ($oldEngine) {
    $saveMsg = "Your current engine is the engine from $oldEngine (before v0.7). Saves made on it can crash on ${PackVersion}: start a new game, or back up your saves before you load one."
    Warn $saveMsg
    $todo.Add($saveMsg)
}

# GPU decides the OptiScaler step and the default video settings below.
$gpu = $GpuName
if (-not $gpu) {
    try { $gpu = (Get-CimInstance Win32_VideoController -ErrorAction Stop | Select-Object -Expand Name) -join ' / ' } catch { $gpu = '' }
}
$rtx       = $gpu -match 'NVIDIA.*RTX'
$rtxFg     = $gpu -match 'RTX\s*(40|50)\d\d'          # DLSS frame gen without any unlock
$needsUnlk = $gpu -match 'RTX\s*(20|30|40)\d\d'       # unlock: 20/30 get FG, 40 gets 3x/4x
if ($Amd) {
    if ($rtx) { Warn "this PC has an NVIDIA RTX card ($gpu). The AMD installer sets it up for FSR; for DLSS run 'INSTALL - Standard (no DLSS 5).bat' instead." }
    $rtx = $rtxFg = $needsUnlk = $false
} elseif ($Dlss5 -and $gpu -and -not $rtx) {
    Bad "DLSS 5 needs an NVIDIA RTX card, this PC has: $gpu. Run 'INSTALL - AMD.bat' (AMD) or 'INSTALL - Standard (no DLSS 5).bat' instead. Nothing was changed."
    Pause-End 1
}

# FSR frame gen 3x to 6x (NoExcuse-FG by versodv, adapted by Jundolla): a drop-in for AMD's own frame gen DLL.
# RX 9000 only: older Radeons need shader files built on the player's PC, every other card keeps AMD's DLL (2x).
$mfg = $(if ($s7) { "$($s7.FullName)\AMD RX 9000 only - FSR frame gen 3x to 6x\bin" })
if ($Amd -and $gpu -match 'RX\s*90\d\d' -and $gpu -notmatch 'NVIDIA' -and $mfg -and (Test-Path -LiteralPath $mfg)) {
    $names = @(Get-ChildItem -LiteralPath $mfg -File | ForEach-Object { "Anomaly\bin\$($_.Name)" })
    foreach ($p in @($place | Where-Object { $names -contains $_.Rel })) { [void]$place.Remove($p) }
    Add-Set "FSR frame gen 3x to 6x" $mfg "Anomaly\bin"
    Good "RX 9000: FSR frame gen up to 6x (NoExcuse-FG)"
}

# HAGS (Hardware-accelerated GPU scheduling) should be on for the DX12 exe. Read only: the
# installer never changes Windows settings, it tells you where the switch is.
if ($place | Where-Object { $_.Rel -like '*\AnomalyDX12.exe' }) {
    $hags = Get-HwSchMode
    if ($hags -eq 2) { Good "GPU scheduling (HAGS): on" }
    else {
        $hagsMsg = "Hardware-accelerated GPU scheduling (HAGS) is $(if ($null -eq $hags) { 'off or not available' } else { 'off' }). The DX12 exe is meant to run with it on. Turn it on in Windows: Settings > System > Display > Graphics > Default graphics settings > Hardware-accelerated GPU scheduling, then restart Windows."
        Warn $hagsMsg
        $todo.Add($hagsMsg)
    }
}

# OptiScaler (STEP 6, janblade's F5 build). Its built-in unlock ([MFGUnlock]
# RTX40/RTX2030 = detect) only switches on for the GPU family that needs it.
# Installed automatically on RTX 20/30/40, or anywhere with -Dlss5.
$doOpti = $needsUnlk -or $Dlss5

# DLSS 5 on AMD: makes the two model files from NVIDIA's DLL with the pack's scripts (STEP 8
# linux-model-tools; this is extract_model.sh for Windows) on the pack's own Python. Mochi's Windows tool
# only takes an unmodified NVIDIA DLL and the pack's is not one, so it failed on every Windows PC.
# The scripts sit beside python.exe: that Python searches no other folder (and no Python of the player's).
function Build-AmdModel ($pyDir, $dll, $tools, $work, $outDir) {
    function Invoke-Py ($script, [string[]]$rest) {
        $line = (@("$pyDir\$script") + $rest | ForEach-Object { '"' + $_ + '"' }) -join ' '
        # not Start-Process: its redirection fails on a folder name with [ ] in it
        $si = New-Object Diagnostics.ProcessStartInfo("$pyDir\python.exe", "-X utf8 -B $line")
        $si.UseShellExecute = $false
        $si.RedirectStandardOutput = $true; $si.RedirectStandardError = $true
        $si.StandardErrorEncoding = [Text.Encoding]::UTF8
        $p = [Diagnostics.Process]::Start($si)
        $null = $p.StandardOutput.ReadToEndAsync()    # drained so the script never waits on a full pipe
        $err = $p.StandardError.ReadToEnd()
        $p.WaitForExit()
        if ($p.ExitCode) { throw "the model build stopped in $script (exit code $($p.ExitCode)): $(@($err.Trim() -split '\r?\n')[-1])" }
    }
    [void][IO.Directory]::CreateDirectory($work)
    Get-ChildItem -LiteralPath $tools -Filter '*.py' -File | Copy-Item -Destination $pyDir
    $n = 0
    foreach ($m in @{ Res = 'WEIGHTS_HT'; Tag = ''; Post = 'block70.layer0.layer'; Bin = 'dlssnr.bin' },
                   @{ Res = 'WEIGHTS_CC_SMALL_FP8'; Tag = '-small'; Post = 'block30.layer0.layer'; Bin = 'dlssnr-small.bin' }) {
        $n++; Say "    model $n of 2..."
        $w = "$work\$($m.Res)"
        [void][IO.Directory]::CreateDirectory("$w\graph")
        Copy-Item -LiteralPath "$tools\descriptor$($m.Tag).json" -Destination "$w\graph\descriptor.json"
        Invoke-Py 'inspect_nr.py' $dll, '--output', "$w\inventory", '--extract', '--resource', $m.Res
        Invoke-Py 'unpack_swin_family.py' '--artifacts', $w, '--output', "$w\unpacked", '--max-c', '256'
        Invoke-Py 'unpack_splitswin.py' '--artifacts', $w, '--output', "$w\unpacked-splitswin"
        Invoke-Py 'unpack_vit.py' '--artifacts', $w, '--output', "$w\unpacked-vit"
        Invoke-Py 'unpack_preblock.py' "$w\inventory\weights\block0.layer0.layer.bin", "$w\unpacked-preblock"
        Invoke-Py 'unpack_postblock.py' "$w\inventory\weights\$($m.Post).bin", "$w\unpacked-postblock"
        Invoke-Py 'pack_model.py' '--root', $w, '--list', "$tools\model-files$($m.Tag).txt", '--out', "$outDir\$($m.Bin)", '--verify', "$tools\model-files$($m.Tag).sha256"
        [IO.Directory]::Delete($w, $true)    # our own temp folder; keeps the peak disk use low
    }
}

$optiIni = $null
Head "OptiScaler (frame gen unlock$(if ($Dlss5) { ' + DLSS 5' }))"
Say "  GPU: $(if ($gpu) { $gpu } else { 'unknown' })"
$amdStage = $null
if ($Amd -and -not $AmdDlss5 -and -not $Yes -and -not $DryRun) {
    Say ""
    Say "  Your install gets FSR upscaling and FSR frame generation. DLSS 5 on AMD is extra:"
    Say "  experimental, costs fps, tested on Linux with an RX 9070 XT, NOT tested on Windows yet."
    $AmdDlss5 = $(try { (Read-Host "Add DLSS 5 for AMD (RX 6000 / 7000 / 9000)? (Y/N, Enter = no)") -match '^\s*(y|yes)\s*$' } catch { $false })
}
if ($Amd -and $AmdDlss5 -and $DryRun) { Say "  (dry run: would unpack STEP 8 and build the DLSS 5 model)" }
if ($Amd -and $AmdDlss5 -and -not $DryRun) {
    # Everything is unpacked and built in a temp folder first: if any of it fails, the normal FSR install goes on.
    $s8 = Step-Dir 'STEP 8'; $s6 = Step-Dir 'STEP 6'
    $tmp8 = "$env:TEMP\slopray_amd_$PID"
    try {
        if (-not $s8 -or -not $s6) { throw "STEP 6 or STEP 8 folder missing from this pack" }
        Say "  unpacking and building the DLSS 5 model, 1 to 3 minutes. Leave this window open..."
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $zip = Get-ChildItem -LiteralPath $s8.FullName -Filter 'AMDNR-Mochi-*.zip' | Select-Object -First 1
        if (-not $zip) { throw "AMDNR-Mochi-*.zip missing from STEP 8" }
        [IO.Compression.ZipFile]::ExtractToDirectory($zip.FullName, "$tmp8\AMDNR-M")
        $out8 = "$tmp8\bin"
        [void][IO.Directory]::CreateDirectory($out8)
        # the engine loads these two itself (v0.8.1): no OptiScaler, no dxgi.dll
        foreach ($f in 'MochizukiNrRuntime.dll', 'dlssnr-amd') { Move-Item -LiteralPath "$tmp8\AMDNR-M\$f" "$out8\$f" }
        # the model is read out of the NVIDIA file; only the exact tested result is used
        $py = Get-ChildItem -LiteralPath $s8.FullName -Filter 'python-*-embed-amd64.zip' | Select-Object -First 1
        if (-not $py) { throw "python-*-embed-amd64.zip missing from STEP 8" }
        [IO.Compression.ZipFile]::ExtractToDirectory($py.FullName, "$tmp8\py")
        Build-AmdModel "$tmp8\py" "$($s6.FullName)\nvngx_dlssnr.dll" "$($s8.FullName)\linux-model-tools" "$tmp8\work" "$out8\dlssnr-amd"
        foreach ($l in Get-Content -LiteralPath "$($s8.FullName)\model.sha256") {
            $h, $f = $l.Trim() -split '\s+', 2
            if (-not (Test-Path -LiteralPath "$out8\dlssnr-amd\$f") -or (Get-Sha "$out8\dlssnr-amd\$f") -ne $h) {
                throw "the model $f was not built correctly"
            }
        }
        $amdStage = $out8
        Add-Set "AMD DLSS 5" $out8 "Anomaly\bin"
        Good "AMD DLSS 5 ready: model built and checked"
    } catch {
        $AmdDlss5 = $false
        $amdMsg = "DLSS 5 for AMD was NOT added: $($_.Exception.Message). FSR is installed as normal."
        Warn $amdMsg; $todo.Add($amdMsg)
        try { [IO.Directory]::Delete($tmp8, $true) } catch { }
    }
}
# v0.8.0 put DLSS 5 for AMD in through OptiScaler (dxgi.dll). The engine runs it itself now and has no
# spoofing any more, so those files come out again (as part of the recorded run).
$oldAmd = @()
# a file an earlier Slop-Ray install put in and its record still stands for
function Test-Recorded ($rel) { $e = $(if ($sr.Record) { $sr.Record.files[$rel] }); [bool]($e -and $e.installedHash -and $e.installedHash -ne 'absent') }
$flow = $(if ($sr.Record) { $sr.Record.files['Anomaly\bin\AMDNRFinalImageFlow.dll'].installedHash })
if ($flow -and $flow -ne 'absent') {      # 'absent': already taken out, the player's own file is in the backup
    $planned = @($place | ForEach-Object { $_.Rel })
    $oldAmd = @($sr.Record.files.Keys | Where-Object {
        $_ -match '^Anomaly\\bin\\(dxgi\.dll|AMDNRFinalImageFlow\.dll|OptiScaler\.ini|OptiScaler\\.+)$' -and $planned -notcontains $_ -and
        $sr.Record.files[$_].installedHash -and $sr.Record.files[$_].installedHash -ne 'absent' })
    Say "  the old AMD DLSS 5 files (OptiScaler) will be removed: the engine does it itself now"
}
if ($amdStage) {
    $optiNote = "DLSS 5 for AMD (Mochi): installed in Anomaly\bin, experimental and OFF. Turn it on in game: Settings > Video > Basic > Neural Rendering"
} elseif (-not $doOpti) {
    Say "  not needed on this GPU (RTX 50 has 3x/4x built in; other GPUs use FSR)."
    $optiNote = "OptiScaler: not installed, not needed on this GPU ($gpu)"
    if ($oldAmd.Count) {
        $optiNote = "OptiScaler from v0.8.0's AMD DLSS 5: removed. DLSS 5 for AMD is now Settings > Video > Basic > Neural Rendering"
    } elseif ((Test-Recorded 'Anomaly\bin\dxgi.dll') -and (Test-Ours $sr 'Anomaly\bin\dxgi.dll' $(if (Test-Path -LiteralPath "$anomaly\bin\dxgi.dll") { Get-Sha "$anomaly\bin\dxgi.dll" } else { '' }))) {
        $optiNote = "OptiScaler / DLSS 5 from an earlier install is still in Anomaly\bin. To remove it, run UNINSTALL, then this installer again"
        Warn $optiNote
    }
} else {
    $s6 = Step-Dir 'STEP 6'
    $existing = "$anomaly\bin\dxgi.dll"
    $ok = [bool]$s6
    if (-not $s6) { Bad "STEP 6 folder missing from this pack" }
    if ($ok -and (Test-Path -LiteralPath $existing) -and
        (Get-Item -LiteralPath $existing).VersionInfo.OriginalFilename -ne 'OptiScaler.dll' -and
        -not (Test-Ours $sr 'Anomaly\bin\dxgi.dll' (Get-Sha $existing))) {
        Warn "Anomaly\bin\dxgi.dll exists and is NOT OptiScaler (ReShade?). Not overwriting it."
        $optiNote = "OptiScaler: NOT installed, Anomaly\bin\dxgi.dll is another program (ReShade?). Remove it and run again for the frame gen unlock"
        Warn "No frame gen unlock: on RTX 20/30 the game menu will show no DLSS frame gen."
        $ok = $false
    }
    if ($ok) {
        # licences stay in the pack, not in the game folder
        $skip = @('README.md', 'TROUBLESHOOTING.md', 'LICENSE', 'Licenses\*')
        if (-not $Dlss5) { $skip += 'nvngx_dlssnr.dll' }   # 276 MB NR model, DLSS 5 only
        if ($Dlss5) { $skip += 'OptiScaler.ini'; $optiIni = "$($s6.FullName)\OptiScaler.ini" }   # edited copy added below
        Add-Set "OptiScaler" $s6.FullName "Anomaly\bin" $skip
        Good "OptiScaler F5 $OptiVersion"
        if ($needsUnlk) { Good "frame gen unlock will be ready: pick DLSS 2x/3x/4x in Settings > Video > Basic" }
        $optiNote = "OptiScaler F5 $($OptiVersion): installed in Anomaly\bin (INS opens its menu in game)" + $(if ($Dlss5) { ", DLSS 5 on" } else { "" })
    }
}

# Files another OptiScaler setup left in Anomaly\bin break the game, also after its own remove script (player report
# 2026-12-24). What this run places or an earlier one recorded stays. Logs are harmless.
$planned = @($place | ForEach-Object { $_.Rel }) + @(if ($optiIni) { 'Anomaly\bin\OptiScaler.ini' })
$optiLeft = @(Get-OptiScalerLeftovers $sr | ForEach-Object { $_ } |
              Where-Object { $planned -notcontains $_ -and $_ -notlike '*.log' -and -not (Test-Recorded $_) })

# --- 5. MO2 profile ------------------------------------------------------
# (Decode-QtValue for the Qt-encoded selected_profile lives in SlopRay.psm1)

$ini = "$gamma\ModOrganizer.ini"
$modlist = $null
if (Test-Path -LiteralPath $ini) {
    $line = [IO.File]::ReadAllLines($ini, $utf8) | Where-Object { $_ -match '^selected_profile=' } | Select-Object -First 1
    if ($line) {
        $prof = Decode-QtValue ($line.Substring('selected_profile='.Length))
        $p = "$gamma\profiles\$prof\modlist.txt"
        if (Test-Path -LiteralPath $p) { $modlist = $p }
    }
}
if (-not $modlist) {
    $all = @(Get-ChildItem -LiteralPath "$gamma\profiles" -Directory -ErrorAction SilentlyContinue |
             Where-Object { Test-Path -LiteralPath "$($_.FullName)\modlist.txt" })
    if ($all.Count -eq 1) { $modlist = "$($all[0].FullName)\modlist.txt" }
}
$lines = @()
if ($modlist) {
    $lines = @([IO.File]::ReadAllLines($modlist, $utf8))
    Good "MO2 profile: $(Split-Path (Split-Path $modlist -Parent) -Leaf)"
} else {
    Warn "could not tell which MO2 profile is active - you will tick the mods by hand"
}
# the pack's own mods ("Add-on - Atmospherics RC7 users", "3 - ...") must never count
# as the player's mod: the RC7 pattern matched our own add-on and kept it on forever
function Is-PackMod ($name) {
    $name -like 'Add-on - *' -or $name -match '^\d - ' -or $sr.ModNames.ContainsKey($name) -or
    (Test-Path -LiteralPath "$modsDir\$name\slopray-mod.json")
}
function Is-Enabled ($pattern) {
    if ($modlist) { return [bool]($lines | Where-Object { $_.StartsWith('+') -and $_.Substring(1) -like $pattern -and -not (Is-PackMod $_.Substring(1)) }) }
    return [bool](Get-ChildItem -LiteralPath $modsDir -Directory -ErrorAction SilentlyContinue | Where-Object { $_.Name -like $pattern -and -not (Is-PackMod $_.Name) })
}
# a ticked mod (any name) that ships this file; folder names are whatever the player typed
function Is-EnabledByFile ($rel) {
    $names = if ($modlist) { $lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } }
             else { Get-ChildItem -LiteralPath $modsDir -Directory -ErrorAction SilentlyContinue | ForEach-Object Name }
    foreach ($n in $names) { if (Is-PackMod $n) { continue }; if (Test-Path -LiteralPath "$modsDir\$n\$rel") { return $true } }
    return $false
}
# the highest-priority ticked mod (not ours) that ships this file = the copy MO2 uses; $null if none
function Get-WinningMod ($rel) {
    $names = if ($modlist) { $lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } }
             else { Get-ChildItem -LiteralPath $modsDir -Directory -ErrorAction SilentlyContinue | ForEach-Object Name }
    foreach ($n in $names) { if (Is-PackMod $n) { continue }; if (Test-Path -LiteralPath "$modsDir\$n\$rel") { return $n } }
    return $null
}
# same, but the file must also contain $text
function Is-EnabledByFileText ($rel, $text) {
    $names = if ($modlist) { $lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } }
             else { Get-ChildItem -LiteralPath $modsDir -Directory -ErrorAction SilentlyContinue | ForEach-Object Name }
    foreach ($n in $names) {
        if (Is-PackMod $n) { continue }
        $p = "$modsDir\$n\$rel"
        if ((Test-Path -LiteralPath $p) -and (Select-String -LiteralPath $p -Pattern $text -SimpleMatch -Quiet)) { return $true }
    }
    return $false
}

# --- Glossy Puddles add-on: built from the player's own Glossy shader -----
# brodrigz's Glossy compat file is Glossy's own deffer_impl_flat.ps plus two DLSS
# lines (checked 2026-11-12: Glossy 2.5 + these lines == his 0.721 file exactly).
# Glossy changes that shader between versions (2.1 .. 2.5) and between its
# "PBR" (Atmos RC7/RC8) and "SSS" (stock Atmos) builds, and a mismatched copy
# fails to compile. Adding the lines to the player's own file fits every one.
function Add-GlossyDlss ($text) {
    if ($text -match 'ssfx_mv_calc') { return $text }      # already has them
    $eol = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
    $ls = New-Object System.Collections.Generic.List[string]
    $ls.AddRange([string[]]($text -split [regex]::Escape($eol)))
    $inc = @(for ($i = 0; $i -lt $ls.Count; $i++) { if ($ls[$i] -match '^\s*#include\s+"') { $i } })
    if ($inc.Count -eq 0) { return $null }
    $common = @($inc | Where-Object { $ls[$_] -match '^\s*#include\s+"common\.h"' })
    $start = -1
    for ($i = 0; $i -lt $ls.Count; $i++) { if ($ls[$i] -match '^\s*O\s*=\s*pack_gbuffer\s*\(') { $start = $i; break } }
    if ($start -lt 0) { return $null }
    $end = -1
    for ($i = $start; $i -lt $ls.Count; $i++) {
        if (($ls[$i] -split '//', 2)[0].TrimEnd().EndsWith(');')) { $end = $i; break }
    }
    if ($end -lt 0) { return $null }
    # after the statement (past one blank line, as brodrigz places it), then the
    # include right after common.h; the include point is earlier, so insert it last
    $atVel = if ($end + 1 -lt $ls.Count -and -not $ls[$end + 1].Trim()) { $end + 2 } else { $end + 1 }
    $ls.InsertRange($atVel, [string[]]@(
        '  // Preserve Glossy Puddles shading while supplying temporal motion.',
        '  O.velocity = ssfx_mv_calc(I.vel_curr, I.vel_prev, 0, 0);'))
    $atInc = $(if ($common.Count) { $common[-1] } else { $inc[-1] }) + 1
    $ls.Insert($atInc, '#include "screenspace_mvectors.h"')
    return ($ls -join $eol)
}
# Glossy 3.x floating debris (duckweed mat, scum, leaves) in PiP scopes (v0.7.9, found by Trohm): the engine
# replays into the scope's Reference capture only shaders that declare scope_reference_particle_transfer
# (engine gamedata, in the db0), whose x is 1 there: the colour is clamped to >= 0. Each debris pixel shader's
# "O.color = gpd_*_main(I);" gets that clamp; null when the file has no such single line. Branchless on
# purpose: scope_reference_particle()'s if makes fxc fail on these shaders ("internal error: argument pulled
# into unrelated predicate"), and Trohm's patch used the same lerp/step.
function Add-GlossyPipDebris ($text) {
    if ($text -match 'scope_reference_particle_transfer') { return $text }   # already patched
    $eol = if ($text.Contains("`r`n")) { "`r`n" } else { "`n" }
    $rx = [regex]'(?m)^([ \t]*)O\.color[ \t]*=[ \t]*(gpd_\w+_main[ \t]*\([ \t]*I[ \t]*\))[ \t]*;'
    if ($rx.Matches($text).Count -ne 1) { return $null }
    $text = $rx.Replace($text, [Text.RegularExpressions.MatchEvaluator]{ param($m)
        $i = $m.Groups[1].Value
        "${i}float4 gp_pip_color = $($m.Groups[2].Value);$eol" +
        "${i}gp_pip_color.rgb = lerp(gp_pip_color.rgb, max(gp_pip_color.rgb, 0), step(0.5, scope_reference_particle_transfer.x));$eol" +
        "${i}O.color = gp_pip_color;" })
    return "#include `"scope_reference_particle_transfer.h`"$eol" + $text
}
# highest-priority ticked mod that is Glossy Puddles (monkey_gloss.script) and ships the shader
function Find-GlossyShader {
    $names = if ($modlist) { $lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } }
             else { Get-ChildItem -LiteralPath $modsDir -Directory -ErrorAction SilentlyContinue | ForEach-Object Name }
    foreach ($n in $names) {
        if (Is-PackMod $n) { continue }
        $sh = "$modsDir\$n\gamedata\shaders\r3\deffer_impl_flat.ps"
        if ((Test-Path -LiteralPath "$modsDir\$n\gamedata\scripts\monkey_gloss.script") -and (Test-Path -LiteralPath $sh)) {
            return @{ Mod = $n; Path = $sh
                      V25 = Test-Path -LiteralPath "$modsDir\$n\gamedata\shaders\r3\erandis_puddle_ripples.h" }
        }
    }
    return $null
}
$glossyFiles = [ordered]@{}; $glossyMeta = $null
function Install-GlossyAddon ($name) {
    $src = Find-GlossyShader
    # no ticked Glossy mod ships deffer_impl_flat.ps: Glossy Puddles 1.x replaces only terrain shaders,
    # so there is nothing to merge (the Atmos / pack copy of that shader stays in use)
    if (-not $src) {
        Say "  skipped $name (your Glossy Puddles has no deffer_impl_flat.ps: nothing to merge)"
        return
    }
    $patched = Add-GlossyDlss ([IO.File]::ReadAllText($src.Path))
    if (-not $patched) {
        Warn "Glossy Puddles: unknown shader layout in '$($src.Mod)' - add-on skipped"
        $todo.Add("Glossy Puddles: install the matching zip from STEP 3\Glossy (manual only), by hand")
        return
    }
    # built again on every run, so a Glossy update on your side is picked up
    $script:glossyFiles = [ordered]@{ 'deffer_impl_flat.ps' = $patched }
    $debris = @()
    foreach ($f in Get-ChildItem -LiteralPath (Split-Path $src.Path) -File -Filter 'gp_debris*' -ErrorAction SilentlyContinue |
                   Where-Object { $_.Extension -in '.h', '.ps' } | Sort-Object Name) {
        $t = [IO.File]::ReadAllText($f.FullName)
        if ($t -notmatch '(?m)^\s*O\.color\s*=\s*gpd_' -and $t -notmatch 'scope_reference_particle_transfer') { continue }
        $p = Add-GlossyPipDebris $t
        if ($p) { $script:glossyFiles[$f.Name] = $p; $debris += $f.Name }
        else { Warn "Glossy Puddles: unknown debris shader layout in '$($f.Name)' - its debris stays out of PiP scopes" }
    }
    $what = if ($debris.Count) { 'DLSS motion vectors + floating debris in PiP scopes' } else { 'DLSS motion vectors' }
    $script:glossyMeta = "[General]`r`ngameName=stalkeranomaly`r`nmodid=0`r`nversion=1.0.0`r`ncomments=built by the installer from '$($src.Mod)' + $what`r`n"
    $script:modPlan.Add(@{ Name = $name; Zip = $null })
    # the version label from section 5b's family (Glossy 3.x also ships erandis_puddle_ripples.h, 2.5's marker)
    $glLabel = switch ($glossyFamily) { '3' { ', Glossy 3.x' } '2.7' { ', Glossy 2.7' } default { if ($src.V25) { ', Glossy 2.5' } } }
    Good "$name (built from your '$($src.Mod)'$glLabel)"
    $script:installed.Add($name)
}

# Mods this pack replaces: unticked in section 7, and never read as the player's shaders below.
$conflicts = @(
    'BODYCAM - PiP & 3DSS COMPATIBILITY PATCH*', 'Bodycam API Shim*',
    'DLSS FSR3 Compatibility Patch*', 'DLSS / FSR3 Compatibility Patch*', 'DLSS Compatibility*',
    'dlss binaries*compatibility*', 'dlss-binaries*', 'DLSS-FSR3 Compat Patch remerged - *',
    'Bodycam 0.3 DLSS Shader Merge - *',   # not the 3DSS zoom fix: GAMMA's 3DSS 4.x still needs it (STEP 3 add-on, v0.7.4)
    'Bodycam Scope Effects Guard - *',   # old list-based guard; mod 6 replaces it (both drive scope_effects_enable)
    '3 - DLSS-FSR3 Compat Patch (m1RAGE5)', '5 - DX12 Frame Gen menu',
    'Bodycam-GAMMA-Patch*', 'Bodycam-Grass-Optimisation*',
    'Bodycam GAMMA Patch*',                                 # the player's own MO2/FOMOD install of the patch (pack mod 1 = 2.1.1)
    'Marsh School Chair Physics Fix*',                      # Bling's fix installed by hand; the pack add-on is the same files
    '3 - DLSS-FSR3 Compat Patch remerged (*',               # v0.5.0/v0.5.1 mod 3 (0.71); current one is skipped above
    'Add-on - Glossy Puddles Overhaul users (*',            # manual Glossy zips; the installer builds its own
    'Add-on - Glossy (*',                                   # the same zips, short names from v0.7.1 (path length)
    'Native Upscaling Binaries Compatibility Patch*',       # brodrigz 0.72+ raw patch: reverts our shaders
    'Trohm Slop Fixes*',                                    # Trohm's own test build (v0.8.0 has it: pack mod 8)
    '1 - Bodycam-GAMMA-Patch-1.1.0', '2 - Bodycam-Grass-Optimisation-4.1.0'
)
# Reload animations skipped with Mags Reloaded + Lower Weapon Sprint + Oleh's Fluid Draw + Dynamic Reload Speeds
# (v0.8.0, FixAnimations; its Lower Weapon Sprint part is in Add-on - Sprint): each script is that mod's own file with a few lines added, so it is used only where the
# player has that mod in that version.
$reloadFixName  = 'Add-on - Reload Animation Fix'
$reloadFixBases = [ordered]@{
    'scripts\oleh_fluid_weapon_draw_reload.script' = '7c1b09a5235251c1faa856673ab255e32da59ba4ff6d1ad4df981528a09fd5c9'
    'scripts\ver_dynamic_reload_speeds.script'     = '16312488c4789ae1414ed164d22a974fc245aff7ebc1bb716f5fe2b096a638b1'     # 1.1
}
# 3DSS's thermal battery script with Trohm's fixes (a clip-on thermal sight keeps its charge when it is flipped). A whole
# file made from one 3DSS version (SHA-256 of the text without CR): used only where the player has that version.
$batteryFixName  = 'Add-on - Thermal Battery Fix'
$batteryFixBases = [ordered]@{
    'scripts\z_3dss_thermal_battery.script' = '23a235052f30f524ca9f6ab21fe83b733de176fbb5cc48461c7569789bfd6dd6'
}
function Get-TextSha ($text) {
    $h = [Security.Cryptography.SHA256]::Create()
    try { return -join ($h.ComputeHash([Text.Encoding]::GetEncoding(28591).GetBytes($text.Replace("`r", ''))) | ForEach-Object { $_.ToString('x2') }) }
    finally { $h.Dispose() }
}
# text of the copy MO2 will use after this install: this pack's mods first (highest is last in $modPlan), then the
# player's. Skips mods about to be unticked and xTrohm Blood Decals (old builds had body shaders for one setup only).
function Get-PlannedText ($rel) {
    for ($i = $modPlan.Count - 1; $i -ge 0; $i--) {
        $m = $modPlan[$i]
        if (-not $m.Zip -or $m.Name -like $bloodPattern) { continue }
        if ($m.Only) {
            if ($m.Files.Contains($rel)) { return $m.Files[$rel] }
            if (-not $m.Only[$rel]) { continue }
        }
        $z = [IO.Compression.ZipFile]::OpenRead($m.Zip)
        try {
            $en = $z.Entries | Where-Object { $_.FullName.Replace('/', '\') -eq $rel } | Select-Object -First 1
            if ($en) { $sr2 = New-Object IO.StreamReader ($en.Open(), $latin1); try { return $sr2.ReadToEnd() } finally { $sr2.Dispose() } }
        } finally { $z.Dispose() }
    }
    $names = if ($modlist) { $lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } }
             else { Get-ChildItem -LiteralPath $modsDir -Directory -ErrorAction SilentlyContinue | ForEach-Object Name }
    foreach ($n in $names) {
        if ((Is-PackMod $n) -or $dropNames.ContainsKey($n) -or $n -like 'xTrohm*' -or ($conflicts | Where-Object { $n -like $_ })) { continue }
        if (Test-Path -LiteralPath "$modsDir\$n\$rel") { return [IO.File]::ReadAllText("$modsDir\$n\$rel", $latin1) }
    }
    return $null
}
$latin1 = [Text.Encoding]::GetEncoding(28591)     # every byte survives read + write
$batteryFixZip = $null; $reloadFixZip = $null
# the files of $bases whose original is the one in use
function Get-FittingFiles ($bases) {
    $keep = @{}
    foreach ($rel in $bases.Keys) {
        $t = Get-PlannedText "gamedata\$rel"
        if ($null -ne $t -and (Get-TextSha $t) -in $bases[$rel]) { $keep["gamedata\$rel"] = $true }
    }
    return $keep
}
function Read-ZipText ($zip, $rel) {
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try {
        $en = $z.Entries | Where-Object { $_.FullName.Replace('/', '\') -eq $rel } | Select-Object -First 1
        if (-not $en) { return $null }
        $r = New-Object IO.StreamReader ($en.Open(), $latin1); try { return $r.ReadToEnd() } finally { $r.Dispose() }
    } finally { $z.Dispose() }
}
function Get-RawSha ($text) {
    $h = [Security.Cryptography.SHA256]::Create()
    try { return -join ($h.ComputeHash($latin1.GetBytes($text)) | ForEach-Object { $_.ToString('x2') }) } finally { $h.Dispose() }
}
# a mod made of other mods' files: only the files whose original is in use ($patchAddons)
function Install-PatchAddon ($name, $zip, $bases) {
    $keep = @{}; $files = [ordered]@{}; $other = @()
    foreach ($rel in $bases.Keys) {
        $t = Get-PlannedText "gamedata\$rel"
        if ($null -eq $t) { continue }
        $sha = Get-TextSha $t
        if ($sha -notin $bases[$rel] -and (Get-RawSha $t).Substring(0, 16) -notin $bases[$rel]) { $other += Split-Path $rel -Leaf; continue }
        $own = Read-ZipText $zip "versions\$($sha.Substring(0, 16))\gamedata\$rel"
        if ($null -ne $own) { $files["gamedata\$rel"] = $own } else { $keep["gamedata\$rel"] = $true }
    }
    # Tactical Compass: the two scripts call each other
    $pair = 'gamedata\scripts\markers.script', 'gamedata\scripts\markers_utils.script'
    if (@($pair | Where-Object { $keep[$_] }).Count -eq 1) { foreach ($p in $pair) { $keep.Remove($p) } }
    if ($other.Count) { Say "  $name`: your $($other -join ', ') is another version, yours is kept" }
    $n = $keep.Count + $files.Count
    if (-not $n) {
        Say "  skipped $name (you don't use the mods it is for, or not the versions it was made for)"
        if (Test-Path -LiteralPath "$modsDir\$name") { $dropNames[$name] = $false }
        return
    }
    if (-not $keep.Count) { $keep['none'] = $false }     # an empty table would count as "all files"
    $script:modPlan.Add(@{ Name = $name; Zip = $zip; Only = $keep; Files = $files })
    Good "$name ($n of $($bases.Count) files fit your mods)"
    $script:installed.Add($name)
}
function Install-FittingAddon ($name, $zip, $bases) {
    $keep = Get-FittingFiles $bases
    if (-not $keep.Count) {
        Say "  skipped $name (you don't use the mods it fixes, or not the versions it was made for)"
        if (Test-Path -LiteralPath "$modsDir\$name") { $dropNames[$name] = $false }
        return
    }
    $script:modPlan.Add(@{ Name = $name; Zip = $zip; Only = $keep; Files = @{} })
    Good "$name ($($keep.Count) of $($bases.Count) scripts fit your mods)"
    $script:installed.Add($name)
}

# --- 5b. Shader setup: which SSS, Atmospherics and Glossy MO2 uses (v0.7.8) ----------------------
# Two setups are supported (installer/CONTEXT.md "Shader setup"):
#   A = Screen Space Shaders 24 + Atmospherics RC8.3 (or none): what G.A.M.M.A. ships since 2026-12
#   B = Screen Space Shaders 23.5 + Atmospherics none / stock / RC7 / RC8.0 (HF4) / RC8.1-8.2: older G.A.M.M.A.
# Everything is found by the files of the mod MO2 actually uses, never by folder name (players name folders
# anything), except Atmospherics RC7.6, which ships none of the marker files. A mix of A and B, or Glossy
# Puddles 3.x on SSS 23.5, does not compile (Tools\shader_compat\shader_compat_v078.py): stop and say what to
# change. A version Slop-Ray was not tested with is treated as its family, with a note naming it.
$shaderMarkers = @{   # SHA-256 of one marker file per tested build
    'd175339ed0503e2aa140732665a154d414fa6cc4f616480d47cbde2b708d9b8d' = 'Atmospherics 2.69 RC8.3 (SSS24)'
    '7c61b1040ecb5075bd8c4473978a4f1492761d833218259354a4649229229fbb' = 'Atmospherics 2.69 RC8.3 (SSS24) Hotfix 1'
    'eff9bba2f53047bc753965d8db7d7a6f463dfff893283616bd99ad6f7ebe9c52' = 'Atmospherics 2.69 RC8.2'
    '03b5140ffb55824839d5131e8d5cd7f9d9f65856eb2a3536f7476105938da00c' = 'Atmospherics 2.69 RC8 Hotfix 4'
    '4e9e610c2fd0dfe84d8c79ce8afc89b45f0de4465d510a9e73e5ad04de4a5aff' = 'Screen Space Shaders 24 (Hotfix 1 or 2)'
    '5a0732bd2277256f20ccbd799b7e1ecaca97afd6d711411fff619821763e704c' = 'Screen Space Shaders 23.5'
}
$ssr235 = 'float4 gloss, inout float4 color, float HudMask, inout float2 noise'   # how 23.5 declares SSR
$ssrOld = 'float gloss, inout float3 color'                                        # before 23.5
$sss23Name = '190- Screen Space Shaders 23 - Ascii1457'
$sss24Name = '190- Screen Space Shaders 24 - Ascii1457'
$atmosLatest = '290- Atmospherics Shaders Weathers and Reshade Latest - Hippobot'
function Get-TickedOthers {
    if ($modlist) { return @($lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } | Where-Object { -not (Is-PackMod $_) }) }
    return @(Get-ChildItem -LiteralPath $modsDir -Directory -ErrorAction SilentlyContinue | ForEach-Object Name | Where-Object { -not (Is-PackMod $_) })
}
function Get-MarkerName ($path) {
    $h = Get-Sha $path
    if ($shaderMarkers.ContainsKey($h)) { return $shaderMarkers[$h] }
    return $null
}
$shaderNotes = New-Object System.Collections.Generic.List[string]
$ticked = Get-TickedOthers
# SSS: 24 ships screenspace_materials.h (only SSS 24 does); 23.5 declares SSR its own way
$sss24Mods = @($ticked | Where-Object { Test-Path -LiteralPath "$modsDir\$_\gamedata\shaders\r3\screenspace_materials.h" })
$sss23Mods = @(); $sssOldMods = @()
foreach ($n in $ticked) {
    $h = "$modsDir\$n\gamedata\shaders\r3\screenspace_reflections.h"
    if ($sss24Mods -contains $n -or -not (Test-Path -LiteralPath $h)) { continue }
    if (Select-String -LiteralPath $h -Pattern $ssr235 -SimpleMatch -Quiet) { $sss23Mods += $n }
    elseif (Select-String -LiteralPath $h -Pattern $ssrOld -SimpleMatch -Quiet) { $sssOldMods += $n }
}
$sssFamily = if ($sss24Mods.Count) { '24' } elseif ($sss23Mods.Count) { '23' } else { $null }
# Atmospherics: the mod that wins pbr_brdf_character.h (RC7.7 and later ship it) is the one MO2 uses
$atmosMod = Get-WinningMod 'gamedata\shaders\r3\pbr_brdf_character.h'
$atmosFamily = 'none'
if ($atmosMod) {
    $ar3 = "$modsDir\$atmosMod\gamedata\shaders\r3"
    # RC8.3: atmos_rain_ripples.h. RC8.1 / RC8.2: a HUD header with ATMOS_HUD_MS_PBR, or (no HUD header in this
    # mod) atmos_pbr_code.h, which RC8.0 / HF4 do not ship. RC8.0: a HUD header without the define.
    $atmosFamily = if (Test-Path -LiteralPath "$ar3\atmos_rain_ripples.h") { 'rc83' }
                   elseif (Test-Path -LiteralPath "$ar3\atmos_hud_mtl.h") {
                       if (Select-String -LiteralPath "$ar3\atmos_hud_mtl.h" -Pattern 'ATMOS_HUD_MS_PBR' -SimpleMatch -Quiet) { 'rc82' } else { 'rc8' } }
                   elseif (Test-Path -LiteralPath "$ar3\atmos_pbr_code.h") { 'rc82' }
                   else { 'rc7' }
    $known = Get-MarkerName "$ar3\pbr_brdf_character.h"
    $famName = @{ rc83 = 'RC8.3'; rc82 = 'RC8.1 / RC8.2'; rc8 = 'RC8.0'; rc7 = 'RC7' }[$atmosFamily]
    if ($known) { Good "Atmospherics: $known ('$atmosMod')" }
    else { $shaderNotes.Add("Atmospherics in '$atmosMod' is a build Slop-Ray was not tested with. Treated as $famName by its files; if a shader error shows up, tell us the version.") }
} elseif (@($ticked | Where-Object { $_ -like '*Atmospherics*RC7*' }).Count) {
    $atmosMod = @($ticked | Where-Object { $_ -like '*Atmospherics*RC7*' })[0]; $atmosFamily = 'rc7'   # RC7.6
} elseif (@($ticked | Where-Object { $_ -like '*Atmospherics*' }).Count) {
    $atmosMod = @($ticked | Where-Object { $_ -like '*Atmospherics*' })[0]; $atmosFamily = 'stock'
}
# Glossy Puddles: 3.x ships the gp_debris shaders, 2.7 its afterglow MCM; 3.x is built for SSS 24 only
$glossyMod = Get-WinningMod 'gamedata\scripts\monkey_gloss.script'
$glossyFamily = if (-not $glossyMod) { 'none' }
                elseif (Test-Path -LiteralPath "$modsDir\$glossyMod\gamedata\shaders\r3\gp_debris_common.h") { '3' }
                elseif (Test-Path -LiteralPath "$modsDir\$glossyMod\gamedata\scripts\glossy_puddles_afterglow_mcm.script") { '2.7' }
                else { 'old' }
$setup = $null
if ($modlist) {
    Head "Shader setup"
    if ($sss24Mods.Count -and $sss23Mods.Count) {
        Bad "two Screen Space Shaders versions are ticked: SSS 24 ($($sss24Mods -join ', ')) and SSS 23.5 ($($sss23Mods -join ', ')). They overwrite each other's shaders. In MO2 keep only one (G.A.M.M.A. now uses '$sss24Name'), then run again."
    } elseif (-not $sssFamily) {
        Bad "no Screen Space Shaders 23.5 or 24 is ticked in MO2. This engine needs one: tick '$sss24Name' (current G.A.M.M.A.) or '$sss23Name', or reinstall it with the GAMMA launcher, then run again."
    } elseif ($sssOldMods.Count -and $sssFamily -eq '23' -and ($ticked.IndexOf($sssOldMods[0]) -lt $ticked.IndexOf($sss23Mods[0]))) {
        Bad "an older Screen Space Shaders wins over SSS 23.5 and fails to compile: $($sssOldMods -join ', '). Untick it, then run again."
    } else {
        $sssMod = if ($sssFamily -eq '24') { $sss24Mods[0] } else { $sss23Mods[0] }
        $sssFile = if ($sssFamily -eq '24') { 'screenspace_materials.h' } else { 'screenspace_reflections.h' }
        $known = Get-MarkerName "$modsDir\$sssMod\gamedata\shaders\r3\$sssFile"
        if ($known) { Good "Screen Space Shaders: $known ('$sssMod')" }
        else { $shaderNotes.Add("Screen Space Shaders $sssFamily in '$sssMod' is a build Slop-Ray was not tested with. If a shader error shows up, tell us the version.") }
        if ($sssFamily -eq '24' -and $atmosFamily -in 'rc7', 'rc8', 'rc82', 'stock') {
            Bad "'$atmosMod' is an Atmospherics built for Screen Space Shaders 23.5; it does not compile with SSS 24. Tick G.A.M.M.A.'s '$atmosLatest' (Atmospherics RC8.3) instead, or untick it, then run again."
        } elseif ($sssFamily -eq '23' -and $atmosFamily -eq 'rc83') {
            Bad "'$atmosMod' is Atmospherics RC8.3, built for Screen Space Shaders 24; it does not compile with SSS 23.5. Tick '$sss24Name' instead of '$($sss23Mods[0])' (current G.A.M.M.A.), or use an older Atmospherics, then run again."
        } elseif ($sssFamily -eq '23' -and $glossyFamily -eq '3') {
            Bad "'$glossyMod' is Glossy Puddles 3.x, built for Screen Space Shaders 24; it does not compile with SSS 23.5. Use Glossy Puddles 2.7 with SSS 23.5, or switch to SSS 24, then run again."
        } elseif ($atmosFamily -eq 'rc83' -and $glossyFamily -in '2.7', 'old') {
            Bad "'$glossyMod' is a Glossy Puddles older than 3.0; it does not compile with Atmospherics RC8.3 (about 100 shader errors). Install Glossy Puddles Overhaul 3.1 or untick '$glossyMod', then run again."
        } else {
            $setup = if ($sssFamily -eq '24') { 'A' } else { 'B' }
            $atmosText = if ($atmosMod) { "Atmospherics $(@{ rc83 = 'RC8.3'; rc82 = 'RC8.1 / RC8.2'; rc8 = 'RC8.0'; rc7 = 'RC7'; stock = '(stock)' }[$atmosFamily])" } else { 'no Atmospherics' }
            Good "setup $setup`: SSS $sssFamily, $atmosText$(if ($glossyMod) { ", Glossy Puddles $glossyFamily" })"
        }
    }
    foreach ($n in $shaderNotes) { Warn $n; $todo.Add($n) }
}

# --- 6. unpack mods ------------------------------------------------------
# modlist edits collected below: tick = force "+", drop = remove line (true) or untick (false)
$tickNames = @{}; $dropNames = @{}
# v0.7.7: Texture Streaming replaced Texture Residency. Pack mod 7 is still shipped (its MCM page and
# cvars load without errors) but installed UNTICKED: the engine no longer reads its settings. The
# installer no longer writes r__tex_res_budget_target. Texture detail is Video > Basic > Texture
# streaming budget.
$texPattern = '7 - Tex Residency Classes*'
$texResMigrate = $false
# The engine's blood defaults (drips, depth, hole size) are read by this mod's shader only, so it is ticked.
# v0.8.0 installed it unticked: ticked once for those installs (the record remembers), the player's choice after that.
$bloodPattern = '9 - xTrohm Blood Decals*'
$bloodTickedBefore = [bool]($sr.Record -and $sr.Record.bloodDecalsOn)
# v0.7.7: Steam Audio is off by default. A mod with baked level data in gamedata\steam_audio (Bodycam's
# "Steam Audio Cache", downloaded separately) makes the engine switch it on by itself at the first level
# (snd_steam_audio_auto), and it costs FPS in big levels (Jupiter). Unticked once per install (the record
# remembers); a player who ticks it again keeps it. The uninstaller ticks it back.
$steamCachePattern = '*Steam Audio Cache*'
$steamCacheOff = @()
if ($modlist -and -not ($sr.Record -and $sr.Record.steamCacheOff)) {
    $steamCacheOff = @($lines | Where-Object { $_.StartsWith('+') -and $_.Substring(1) -like $steamCachePattern } | ForEach-Object { $_.Substring(1) })
    foreach ($n in $steamCacheOff) { $dropNames[$n] = $false }
}
Head "MO2 mods to unpack"
$installed = New-Object System.Collections.Generic.List[string]
$modPlan = New-Object System.Collections.Generic.List[object]
$packNames = @{}     # every mod this pack ships, used or not
function Install-Mod ($zip) {
    $name = [IO.Path]::GetFileNameWithoutExtension($zip)
    $z = [IO.Compression.ZipFile]::OpenRead($zip)
    try { $hasGd = [bool]($z.Entries | Where-Object { $_.FullName -match '^gamedata[\\/]' } | Select-Object -First 1) } finally { $z.Dispose() }
    if (-not $hasGd) { Bad "$name has no gamedata folder in the pack"; return }
    $script:modPlan.Add(@{ Name = $name; Zip = $zip })
    Good $name
    $script:installed.Add($name)
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
if (-not (Test-Path -LiteralPath $modsDir)) { Bad "no GAMMA\mods folder at $modsDir" }
else {
    $s2 = Step-Dir 'STEP 2'
    if (-not $s2) { Bad "STEP 2 folder missing from this pack" }
    else { foreach ($z in Get-ChildItem -LiteralPath $s2.FullName -Filter '*.zip' | Sort-Object Name) { $packNames[$z.BaseName] = $true; Install-Mod $z.FullName } }

    # add-ons only for mods you actually have ticked. Order here = lowest
    # priority first; Glossy Puddles must beat the Atmospherics one.
    Head "Add-ons for mods in your list"
    # v0.7.8: the Atmospherics family comes from section 5b (the mod MO2 actually uses; v0.7.7 learned that
    # the hard way: RC8.2 ticked under RC8 Hotfix 4 got RC8.1+ add-ons and crashed, player reports 2026-12-11).
    # RC7 and RC8.0 take the RC7 add-on (deffer_impl_flat.ps identical, brodrigz 0.721); RC8.1 / RC8.2 their
    # own (headers with the per-frame noise held still under the upscaler). Setup A (SSS 24 + RC8.3 or none)
    # takes none of them: RC8.3's and SSS 24's own shaders already carry what the engine needs, and the
    # SSS 23-era copies would replace them (shader_compat_v078: A compiles clean with no Atmospherics add-on).
    $rc7  = $setup -ne 'A' -and $atmosFamily -in 'rc7', 'rc8', 'rc82'
    $rc82 = $setup -ne 'A' -and $atmosFamily -eq 'rc82'
    if ($rc82) {
        # Mods made for RC8.0 that break RC8.1 / RC8.2 shaders (found by Tools\shader_compat, 2026-11-26).
        # Only warnings: what to install is the player's call.
        # Glossy Puddles before 2.7 replaces RC8.1+'s pbr_brdf_terrain.h with one that lacks
        # terrain_puddle / ALBEDO_AMOUNT: about 90 shaders fail. 2.7 ships glossy_puddles_afterglow_mcm.script.
        $gl = Get-WinningMod 'gamedata\scripts\monkey_gloss.script'
        if ($gl -and -not (Is-EnabledByFile 'gamedata\scripts\glossy_puddles_afterglow_mcm.script')) {
            $glMsg = "'$gl' is an older Glossy Puddles than 2.7, and it does not work with Atmospherics RC8.1 / RC8.2 (shader compile errors). Install Glossy Puddles Overhaul 2.7 (PBR Shader Based Weathers) or untick '$gl'."
            Warn $glMsg
            $todo.Add($glMsg)
        }
    }
    # Silencer Overheat's HUD shaders call RC8.0's one-argument HUD main; RC8.1+ and RC8.3 (SSS 24) pass
    # SV_Position too (4 HUD shaders fail, X3013). The pack's add-on (8BitCat's RC8.1 patch) has a Slop-Ray
    # guard on ATMOS_SHARED_H, so it makes the right call on every setup: ticked whenever Silencer is used
    # (v0.7.9: it was RC8.1 / RC8.2 only, and RC8.3 players crashed; found by Trohm).
    $silencer = Is-EnabledByFile 'gamedata\shaders\r3\bc_sh_hud_flat.ps'
    # Wearable Devices packs the bracer / PDA without RC8.1+'s HUD material code and scale tag, so campfires
    # and lamps lit them as world surfaces (a dark patch sliding over the bracer). The add-on's copy calls
    # atmos_hud_hs_tag, which only RC8.1+ ship: ticked only for WD + RC8.1 / RC8.2 (v0.7.4).
    $wearable = Is-EnabledByFile 'gamedata\shaders\r3\wd_deffer_hud.h'
    # Two Atmospherics ticked fight over the same shaders (any versions, RC8.3 included). Only a warning:
    # both stay ticked, the one MO2 uses (section 5b) decides the add-ons, which to keep is the player's call.
    $atmosNames = @(Get-TickedOthers | Where-Object { (Test-Path -LiteralPath "$modsDir\$_\gamedata\shaders\r3\pbr_brdf_character.h") -or $_ -like '*Atmospherics*RC7*' })
    if ($atmosNames.Count -gt 1) {
        $bothMsg = "more than one Atmospherics is ticked: '$($atmosNames -join "', '")'. They overwrite each other's shaders; '$atmosMod' is the one MO2 uses, so the add-ons follow it. Nothing was unticked; in MO2 keep only the one you want."
        Warn $bothMsg
        $todo.Add($bothMsg)
    }
    # an Atmospherics mod with none of the marker files and no RC7 in its name gets the stock add-on
    if ($setup -eq 'B' -and $atmosFamily -eq 'stock') {
        $oddMsg = "'$atmosMod' is not recognised as Atmospherics RC7 or later, so the stock Atmospherics add-on will be used. If it is RC7 or later, check that this is the right version. Nothing was unticked."
        Warn $oddMsg
        $todo.Add($oddMsg)
    }
    # The Bodycam GAMMA Patch 2.1.1 options worth having (v0.8.0): 10 of its 17, in 5 mods. Each file is a mod's own
    # script or shader with a few lines changed, so on another version it would undo that mod's later changes (v0.7.x
    # shipped footsteps for a May 2026 script: silent steps, red console errors). A file is used only while the copy MO2
    # uses is an original listed here: SHA-256 without CR, or 16 characters of the plain file's. A second original
    # that needs its own copy has it in the zip under versions\<first 16>.
    # Lowest priority of the add-ons, so Better Beef's NVGs and Trohm's still win.
    $patchAddons = [ordered]@{
        "Add-on - Script Performance" = [ordered]@{
            'scripts\guards_spawner.script'            = @('50fc0cffea7d4787329dfacfa71ffa141e4d20bde5d2e7ff6e2e675bba71b555')     # 2026-05-05
            'scripts\markers.script'                   = @('2809f25251de5b8b')     # Tactical Compass 420
            'scripts\markers_utils.script'             = @('62720b0d8ce5829a')
            'scripts\perk_based_artefacts.script'      = @('ea7b3b9e6b08a54d8585f642d98afe94c33b1cb41a8a06d63e1bc8f1bf89fa7c',     # 2026-12-13
                                                           'cb333d2eb55b9ac774d806215c0a7c91d3e747ee2ba26881f8e530eaf455fef0')     # 2025-05-09
        }
        "Add-on - Hand Animations" = [ordered]@{
            'scripts\lam2.script'                      = @('664aa528a9f4f68a3f4e551f6e3b90ab66bcbb57fb241fd4cacb7ddb799c2536')
            'scripts\z_beefs_nvgs.script'              = @('b768e880d8f3662915043ae2c00312b6e0529d699b36e4a62a61630496867d16')     # FDDA Redone's copy, not Beef's own: it calls lam2
            'scripts\actor_effects.script'             = @('bdf10380980a07e25016f96df3e5190a4b1296c2da61766bd64ac000837c7650',     # 2026-12-05
                                                           '798310bf27d3c1b2b3bba3dde0e818ff99818fb42a656a8586f2b392e020f53c')     # 2022-11-30
        }
        "Add-on - Sprint" = [ordered]@{
            'scripts\lower_weapon_sprint.script'       = @('c26655639f19a9f997c09acb4783991d4047fb9fa58827b928e1358f180a19fd',     # 3DSS before 5.07
                                                           '2a3a74b36af2f40bea8523142dd4d774e4d1a69ec73de384f5515c8a2c3dddb3',
                                                           'f4d1cbd1d104665fccdccbb345f7e2d2dde3ea9d9d6941b1e9f8634d9ba0fb53',     # 3DSS 5.07
                                                           '2b5fe5a75c32d496fffb1ebd73fa3ed593a9bbb5ecd2b0d117070ba838301fb2',     # mod 467, 2026-05-15
                                                           '2c95864dcc63508207db57c9f3e89a44f56a28e5c5d39a4613466b33d67c1d4d')     # mod 467, 2026-08-26
        }
        "Add-on - Landing and Aiming" = [ordered]@{
            'scripts\liz_inertia_expanded.script'      = @('5c8118d98489385e41066174ba28e50fb52f053f35ccc05b130867719d964761')
            'scripts\liz_inertia_expanded_mcm.script'  = @('45cc72f2b288b54be5492f0c84f882f60543e58298faa4f11ba8915fe08d54f1')
            'scripts\camera_reanim_project.script'     = @('b7e827055ad0c9201568145bfa8761ef1e3799c77d9dd46cb11c0ae0dce088d4',     # 2026-09-08
                                                           '180dba216d10c68cfe3745f3e530ac492b9a8320df309e18874aef2ea264135b')     # 2025-08-04
        }
        "Add-on - SSS 23 Scope Focus" = [ordered]@{
            'shaders\r3\depth_of_field.ps'             = @('44f30b87b2b79cd27200ff81e64f67dad635a1ef79ddcaf39b030c7e4824d851',     # SSS 23
                                                           '76d4523c393bb3878ce8ccba61e5c36b70456899b632c471438f33410da9c9b2')     # Atmospherics
        }
    }
    $addonsRest = [ordered]@{
        # SSS 23 ssfx_il/ssfx_sss_ext + grass fallback + DLSS history fix. ONLY without RC7:
        # RC7 ships its own for every IL/SSR option ("IL Atmospherics", "SSR - Atmospherics"),
        # and an SSS copy on top of them = shader compile error (X3017)
        "Add-on - stock Atmospherics (no RC7)"   = $null
        "Add-on - Atmospherics RC7 users"        = "*Atmospherics*RC7*"
        "Add-on - Atmospherics RC8.2 users"      = $null
        # only the separate download: it has its own callbacks_gameobject.script. The one GAMMA ships since 2026-11
        # ("Jack Harris's Anti Lag") has not, and shares no file with this pack
        "Add-on - Anti-Lag for GAMMA users"      = "Anti_Lag_for_GAMMA*"
        "Add-on - Better Beef's NVGs users"      = "*Better Beef's NVGs*"
        "Add-on - Silencer Overheat RC8.1+ users" = $null
        "Add-on - Wearable Devices RC8.1+ users" = $null
        "Add-on - Glossy Puddles Overhaul users" = "*Glossy Puddles Overhaul*"
        "Add-on - Viper 2 flip crash fix"        = "*Viper2*SuperCustom*"
        "Add-on - 3DSS zoom fix"                 = $null
        # Bling's Marsh School Chair Physics Fix (v0.7.7): RE:DONE South v3.0's two Great Swamps chair scripts
        # rewrote the chairs' physics record too short (NaN positions, 1-2 FPS at the Clear Sky base). Only
        # while the copy MO2 uses is that broken v3.0 script; must beat RE:DONE South (add-ons sit above it).
        "Add-on - REDONE South chair fix"        = $null
        # pack mod 1 (Bodycam GAMMA Patch 2.1.1) needs 3DSS 5.03+: its scripts call z_3dss_shared and 3DSS's
        # bus functions, its shaders include s3ds_exposure.h. On 3DSS 5.02 (what v0.7.6 told players to use)
        # the game crashes at start without these 3DSS 5.05 files + the no-bus shim.
        "Add-on - 3DSS 5.02 helpers"             = $null
        "Add-on - Reload Animation Fix"          = $null
        "Add-on - Thermal Battery Fix"           = $null
    }
    $addons = [ordered]@{}
    foreach ($k in $patchAddons.Keys) { $addons[$k] = $null }
    foreach ($k in $addonsRest.Keys) { $addons[$k] = $addonsRest[$k] }
    # 3DSS mod by GAMMA's folder name (the player's own patch install may also hold z_3dss_shared)
    $tdssOld = @()
    if ($modlist) {
        $tdssOld = @($lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } |
            Where-Object { $_ -like '*3DSS for GAMMA*' -and -not (Is-PackMod $_) -and
                (Test-Path -LiteralPath "$modsDir\$_\gamedata\scripts\z_3d_scopes.script") -and
                -not (Test-Path -LiteralPath "$modsDir\$_\gamedata\scripts\z_3dss_shared.script") })
    }
    $chairRel = 'gamedata\scripts\redone_add_objects_file_MAR.script'
    $chairWinner = Get-WinningMod $chairRel
    $chairBroken = [bool]($chairWinner -and (Select-String -LiteralPath "$modsDir\$chairWinner\$chairRel" -Pattern 'utils_stpk.set_physic_data' -SimpleMatch -Quiet))
    # GAMMA's 3DSS 4.x ships zzz_mspizza_Godis_ZoomCalc.script with a C-style /* */ comment: Lua cannot
    # parse it ("Failed to load script") and the scope zoom control never runs. The add-on is the repaired
    # file (plus alt sights left alone, else zoom 0 blacked out the main scope). Only on 3DSS 4.x while the
    # copy MO2 uses is still broken: 3DSS 5.x zooms its own way, and adding ours there would revive the old
    # zoom control. 5.02 has no such script; GAMMA's 5.03 ships 4.17's broken copy again (it just fails to
    # load). z_3dss_reflex_lens_control.script is in 5.02 and 5.03, not in 4.x.
    $zoomRel = 'gamedata\scripts\zzz_mspizza_Godis_ZoomCalc.script'
    $zoomWinner = Get-WinningMod $zoomRel
    $tdss5 = Is-EnabledByFile 'gamedata\scripts\z_3dss_reflex_lens_control.script'
    $zoomBroken = [bool]($zoomWinner -and -not $tdss5 -and (Select-String -LiteralPath "$modsDir\$zoomWinner\$zoomRel" -Pattern '/*' -SimpleMatch -Quiet))
    foreach ($k in $addons.Keys) { $packNames[$k] = $true }
    $s3 = Step-Dir 'STEP 3'
    $glossyKey = "Add-on - Glossy Puddles Overhaul users"
    foreach ($k in $addons.Keys) {
        $zip = if ($s3) { "$($s3.FullName)\$k.zip" } else { $null }
        # the Glossy add-on is built from the player's own Glossy files, not shipped
        if ($k -ne $glossyKey -and (-not $zip -or -not (Test-Path -LiteralPath $zip))) { Warn "$k missing from pack"; continue }
        $use = if ($addons[$k]) { Is-Enabled $addons[$k] } else { $false }
        if ($k -eq "Add-on - stock Atmospherics (no RC7)") { $use = $setup -ne 'A' -and -not $rc7 }
        # by content too: players name mod folders anything ("BetterBeefsNVGs_indiesunpraiser.19")
        if (-not $use -and $k -eq "Add-on - Atmospherics RC7 users") { $use = $rc7 }
        if ($k -eq "Add-on - Atmospherics RC7 users" -and $rc82) { $use = $false }
        if ($k -eq "Add-on - Atmospherics RC8.2 users") { $use = $rc82 }
        if ($k -eq "Add-on - Silencer Overheat RC8.1+ users") { $use = $silencer }
        if ($k -eq "Add-on - Wearable Devices RC8.1+ users") { $use = $rc82 -and $wearable }
        if ($k -eq "Add-on - 3DSS zoom fix") { $use = $zoomBroken }
        if ($k -eq "Add-on - REDONE South chair fix") { $use = $chairBroken }
        if ($k -eq "Add-on - 3DSS 5.02 helpers") { $use = $tdssOld.Count -gt 0 }
        if ($patchAddons.Contains($k)) {
            if ($k -eq "Add-on - SSS 23 Scope Focus" -and -not (Is-Enabled '*Screen Space Shaders 23*')) {
                Say "  skipped $k (only for Screen Space Shaders 23)"
                if (Test-Path -LiteralPath "$modsDir\$k") { $dropNames[$k] = $false }
            }
            else { Install-PatchAddon $k $zip $patchAddons[$k] }
            continue
        }
        # Better Beef's (not plain Beef's): its nightvision_gen_1.ps needs NVGParams from its
        # night_vision.h; without this add-on mod 3/4 win that header = shader FATAL
        if (-not $use -and $k -eq "Add-on - Better Beef's NVGs users") { $use = Is-EnabledByFileText 'gamedata\shaders\r3\nightvision_gen_1.ps' 'NVGParams' }
        if (-not $use -and $k -eq "Add-on - Glossy Puddles Overhaul users") { $use = Is-EnabledByFile 'gamedata\scripts\monkey_gloss.script' }
        if ($k -eq $batteryFixName) { $batteryFixZip = $zip; continue }     # after 6b
        if ($k -eq $reloadFixName) { $reloadFixZip = $zip; continue }
        if ($use) { if ($k -eq $glossyKey) { Install-GlossyAddon $k } else { Install-Mod $zip } }
        else {
            $why = if ($setup -eq 'A' -and ($k -like '*Atmospherics*' -or $k -like '*RC8.1+*')) { '(Screen Space Shaders 24 setup: its own shaders are used)' }
                   elseif ($k -like '*stock Atmospherics*') { '(Atmospherics RC7 in use)' }
                   elseif ($k -like '*Wearable Devices*' -and $wearable) { '(only for Atmospherics RC8.1 / RC8.2)' }
                   elseif ($k -like '*Anti-Lag*' -and (Is-Enabled "Jack Harris*Anti Lag*")) { "(GAMMA's own Anti-Lag needs no patch)" }
                   elseif ($k -eq 'Add-on - 3DSS zoom fix' -and $tdss5) { '(3DSS 5.x does not use it)' }
                   elseif ($k -eq 'Add-on - 3DSS zoom fix') { '(your 3DSS zoom script is not broken)' }
                   elseif ($k -eq 'Add-on - REDONE South chair fix' -and $chairWinner) { '(your RE:DONE South chair script is already fixed)' }
                   elseif ($k -eq 'Add-on - 3DSS 5.02 helpers') { '(your 3DSS is 5.03 or newer)' }
                   else { "(you don't use that mod)" }
            Say "  skipped $k $why"
            # from an earlier run, for a mod no longer used (e.g. back to stock Atmos): untick
            if (Test-Path -LiteralPath "$modsDir\$k") { $dropNames[$k] = $false }
        }
    }
}

# --- 6a. leftover mods from older Slop-Ray packs --------------------------
# Only folders whose name is an old pack mod AND that hold at least one file
# proven ours by hash. Unproven files in them go to the recovery folder.
$leftovers = @()
if (Test-Path -LiteralPath $modsDir) {
    foreach ($d in Get-ChildItem -LiteralPath $modsDir -Directory) {
        if (-not $sr.ModNames.ContainsKey($d.Name) -or $packNames.ContainsKey($d.Name)) { continue }
        $proof = Get-ChildItem -LiteralPath $d.FullName -Recurse -File -Force | Where-Object {
            $h = Get-Sha $_.FullName; $sr.Cat.Contains($h) -or ($sr.Record -and $sr.Record.files["GAMMA\mods\$($d.Name)\$($_.FullName.Substring($d.FullName.Length + 1))"])
        } | Select-Object -First 1
        if ($proof) { $leftovers += $d.Name; $dropNames[$d.Name] = $true }
        # v0.8.0 dropped or combined these: an edited copy is left there, but must not stay on over newer scripts
        elseif ($d.Name -like 'Add-on - Patch *') { $dropNames[$d.Name] = $false; Say "  $($d.Name): no longer used, unticked (your own files in it are left alone)" }
    }
}
if ($leftovers.Count) { Head "Old Slop-Ray mods to remove"; foreach ($l in $leftovers) { Say "  $l" } }

# --- 6b. 3DSS: only one 3DSS mod ticked ---------------------------------
# Use the 3DSS GAMMA installs ("410- 3DSS for GAMMA": 4.17 on old GAMMA, 5.01 on
# updated GAMMA). Do NOT add a separate 3DSS (e.g. 5.02) next to it: both ship the
# same scope sections (mod_system_3dss_dummy_scopes.ltx) and DLTX stops the game
# with a duplicate-section FATAL (Corrado, 2026-11-05). Fresh GAMMA + 5.02 is also
# reported incompatible, so the pack no longer asks for 5.02.
Head "3DSS (only one 3DSS mod ticked)"
$tdss = Get-ChildItem -LiteralPath $modsDir -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -like '410- 3DSS for GAMMA*' } | Select-Object -First 1
if (-not $tdss) { Warn "no '410- 3DSS for GAMMA' mod found (GAMMA installs it; scopes need it)" }
elseif ($modlist) {
    $extra = @($lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } |
               Where-Object { $_ -ne $tdss.Name -and -not (Is-PackMod $_) -and
                              (Test-Path -LiteralPath "$modsDir\$_\gamedata\configs\mod_system_3dss_dummy_scopes.ltx") })
    foreach ($e in $extra) {
        Warn "second 3DSS mod ticked: '$e' (duplicate sections = FATAL at start). Unticking it, keeping '$($tdss.Name)'."
        $dropNames[$e] = $false
    }
    $tickNames[$tdss.Name] = $true
    if ($extra.Count -eq 0) { Good "only '$($tdss.Name)'" }
}
# built last, when it is settled which mods stay ticked
if ($reloadFixZip) { Install-FittingAddon $reloadFixName $reloadFixZip $reloadFixBases }
if ($batteryFixZip) { Install-FittingAddon $batteryFixName $batteryFixZip $batteryFixBases }
# v0.5.0-dev moved GAMMA's own 410 folder to GAMMA\3DSS_backup when it merged
# 3DSS 5.02. Remember it, so the uninstaller can offer to swap it back.
$legacy3dss = (Test-Path -LiteralPath "$gamma\3DSS_backup" -PathType Container) -and
              -not ($sr.Record -and $sr.Record.legacy3dss)
if ($legacy3dss) { Warn "found GAMMA\3DSS_backup (from v0.5.0-dev): the uninstaller can put it back" }

# --- 6c. Foreign SSS24 setup: its loose Streamline DLLs ---------------------------------------------
# v0.7.8: SSS 24 is supported (setup A), so there is no SSS revert any more: the SSS 24 mod stays ticked.
# A player who followed the Screen Space Shaders 24 guide also has SSS24's own exe and its Streamline DLLs
# loose in Anomaly\bin (sl.*.dll). The exe is replaced by ours like any engine file; the loose DLLs are a
# different Streamline than ours (Anomaly\bin\streamline) and are moved to the backup, so nothing can load
# them. The uninstaller puts them back. demonized's MT-TEST gamedata mod from that guide is section 6d.
# Players an older Slop-Ray switched from SSS24 to SSS 23.5 keep SSS 23.5 (setup B works); the uninstaller
# still undoes that switch from the record.
$foreignSl = @(Get-ChildItem -LiteralPath "$anomaly\bin" -Filter 'sl.*.dll' -File -ErrorAction SilentlyContinue | ForEach-Object { "Anomaly\bin\$($_.Name)" })
if ($foreignSl.Count) {
    Head "Screen Space Shaders 24 guide leftovers"
    Say "  will move $($foreignSl.Count) loose Streamline DLLs from Anomaly\bin to the backup (this engine brings its own)"
}

# --- 6d. other modded-exes gamedata: only ours may be active ----------------
# A ticked mod with its own 00_modded_exes_gamedata.db0 (e.g. demonized's MT-TEST
# from the SSS24 guide) wins over ours in MO2 and does not match this exe.
$foreignDb0 = @()
if ($modlist) {
    foreach ($n in @($lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) } | Where-Object { -not (Is-PackMod $_) })) {
        # any name: "...gamedata.old.db0" is loaded just the same
        $dbs = @(Get-ChildItem -LiteralPath "$modsDir\$n\db\mods" -File -ErrorAction SilentlyContinue |
                 Where-Object { $_.Name -like '*modded_exes_gamedata*' -and $_.Extension -match '^\.x?db' })
        if ($dbs | Where-Object { -not $sr.Cat.Contains((Get-Sha $_.FullName)) }) { $foreignDb0 += $n; $dropNames[$n] = $false }
    }
    if ($foreignDb0.Count) {
        Head "Other modded exes gamedata (must not override this engine's)"
        foreach ($n in $foreignDb0) { Warn "unticking '$n': its 00_modded_exes_gamedata.db0 is for a different exe" }
    }
}

# --- 6f. things that break the pack but are yours to decide (warnings only) --
# Seen in player reports: old bodycam/PiP mods shipping svp_* shaders
# (svp_hooks_inside.h), NVG mods other than Beef's / Better Beef's (Real_NVGs_TEST:
# shader_param_5), and loose shader files in Anomaly\gamedata that win over every
# MO2 mod. Nothing is unticked or deleted here.
Head "Other mods and loose files that can break the pack"
$preflight = New-Object System.Collections.Generic.List[string]
if ($modlist) {
    foreach ($n in @($lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) })) {
        if (Is-PackMod $n) { continue }
        $r3 = "$modsDir\$n\gamedata\shaders\r3"
        if (-not (Test-Path -LiteralPath $r3 -PathType Container)) { continue }
        $svp = @(Get-ChildItem -LiteralPath $r3 -Filter 'svp_*' -File -ErrorAction SilentlyContinue | ForEach-Object Name)
        if ($svp.Count) { $preflight.Add("'$n' ships old bodycam/PiP shaders ($(($svp | Select-Object -First 3) -join ', ')). If the game shows a shader error, untick it.") }
        if ((Test-Path -LiteralPath "$r3\nightvision_gen_1.ps") -and $n -notlike "*Beef's NVG*") {
            $preflight.Add("'$n' replaces the night vision shaders. Only Beef's / Better Beef's NVGs are supported with the pack; if NVGs crash or look wrong, untick it.")
        }
    }
}
$loose = @(Get-ChildItem -LiteralPath "$anomaly\gamedata\shaders" -Recurse -File -ErrorAction SilentlyContinue |
           Where-Object { $_.Name -like 'svp_*' -or $_.Name -like 'scope_*' })
# Model Drop: items_model_drop_physc_mre.ltx and items_model_drop_physc_newfddaanim.ltx
# define the same sections; ticked together in two mods = DLTX duplicate-section FATAL
# at start (Bisanch, v0.6). If one of the two is G.A.M.M.A.'s own "453- Items Model Drop"
# it is unticked (recorded: the uninstaller ticks it again); otherwise only a warning.
if ($modlist) {
    $owners = @{}
    foreach ($n in @($lines | Where-Object { $_.StartsWith('+') } | ForEach-Object { $_.Substring(1) })) {
        foreach ($f in 'items_model_drop_physc_mre.ltx', 'items_model_drop_physc_newfddaanim.ltx') {
            if (-not $owners[$f] -and (Test-Path -LiteralPath "$modsDir\$n\gamedata\configs\items\items\$f")) { $owners[$f] = $n }
        }
    }
    $a = $owners['items_model_drop_physc_mre.ltx']; $b = $owners['items_model_drop_physc_newfddaanim.ltx']
    if ($a -and $b -and $a -ne $b) {
        $kute = @($a, $b) | Where-Object { $_ -like '453- Items Model Drop*' } | Select-Object -First 1
        if ($kute) {
            Warn "'$a' and '$b' both define the Model Drop sections (DLTX FATAL at start). Unticking G.A.M.M.A.'s '$kute'; the uninstaller ticks it again."
            $dropNames[$kute] = $false
        } else {
            $preflight.Add("'$a' and '$b' both define the Model Drop sections (items_model_drop_physc_mre / _newfddaanim): the game stops at start with a DLTX duplicate. Untick one of them.")
        }
    }
}
# ReShade in Anomaly\bin (The Father Of Lies, v0.7.4: a ReShade that was not removed properly broke the
# game until its files were deleted). Only a dll the DX11/DX12 game loads matters: G.A.M.M.A. itself ships
# ReShade 5.7 as dxgi.dll (plus d3d9.dll, ReShade.ini and presets, inert without the dll), so this is a
# pointer for when something breaks, not a fault. The dll names itself in its version info. Nothing is deleted.
foreach ($dll in 'dxgi.dll', 'd3d11.dll', 'd3d12.dll') {
    $p = "$anomaly\bin\$dll"
    if (-not (Test-Path -LiteralPath $p -PathType Leaf)) { continue }
    $vi = (Get-Item -LiteralPath $p).VersionInfo
    if ("$($vi.ProductName) $($vi.FileDescription) $($vi.OriginalFilename)" -notmatch 'ReShade') { continue }
    $preflight.Add("Anomaly\bin\$dll is ReShade $($vi.FileVersion) (G.A.M.M.A. ships one). If the game crashes at start or the picture looks broken, move ReShade's $dll out of Anomaly\bin first: an old or half-removed ReShade is a known cause.")
}
if ($loose.Count) {
    $preflight.Add("$($loose.Count) loose shader file(s) in Anomaly\gamedata\shaders (e.g. $($loose[0].Name)), left by an old bodycam/PiP install. MO2 shows them as 'unmanaged' and they win over the pack: move them out of the Anomaly folder if you get shader errors.")
}
if ($preflight.Count) { foreach ($w in $preflight) { Warn $w } } else { Good "none found" }

# --- 7. tick + order in MO2 ---------------------------------------------
# modlist.txt: FIRST line = HIGHEST priority (= bottom of MO2's left pane).
function Build-Modlist {
    $ours = @{}
    foreach ($n in $installed) { $ours[$n] = $true }
    $head = @(); $rest = @(); $script:unticked = @()
    $seenMod = $false
    foreach ($l in $lines) {
        if (-not $seenMod -and $l.StartsWith('#')) { $head += $l; continue }
        $seenMod = $true
        if ($l.Length -lt 2) { $rest += $l; continue }
        $name = $l.Substring(1)
        if ($ours.ContainsKey($name)) { continue }            # re-added below
        if ($dropNames.ContainsKey($name)) {                  # 3DSS step, old pack mods
            if ($dropNames[$name]) { $script:removedLines += $name }
            else { $rest += "-$name"; $script:unticked += $name }
            continue
        }
        if ($tickNames.ContainsKey($name)) { $rest += "+$name"; continue }
        if ($l.StartsWith('+') -and ($conflicts | Where-Object { $name -like $_ })) {
            $rest += "-$name"; $script:unticked += $name; continue
        }
        $rest += $l
    }
    $top = @()
    $was = Get-ModlistState $lines
    for ($i = $installed.Count - 1; $i -ge 0; $i--) {
        $n = $installed[$i]; $mark = '+'
        if ($n -like $texPattern -or ($n -like $bloodPattern -and $bloodTickedBefore -and $was[$n] -eq '-')) { $mark = '-' }
        $top += "$mark$n"
    }
    return , (@($head) + $top + $rest)
}
$newLines = $null; $removedLines = @()
if ($modlist) { $newLines = Build-Modlist }
elseif ($installed.Count -gt 0) {
    $todo.Add("Open MO2, tick these and drag them to the BOTTOM of the left pane, in this order:")
    foreach ($n in $installed) { $todo.Add("     $n") }
}

# --- 8. DX12 launch entry -----------------------------------------------
$exeTitle = 'Anomaly (DX12 + Frame Gen)'
$iniNew = $null
if (-not (Test-Path -LiteralPath $ini)) {
    $todo.Add("MO2: dropdown > <Edit...> > + > Add from file > Anomaly\bin\AnomalyDX12.exe, name it '$exeTitle'")
} else {
    try {
        $il = @([IO.File]::ReadAllLines($ini, $utf8))
        if (-not ($il -match 'Anomaly \(DX12 \+ Frame Gen\)')) {
            $exe = "$anomaly\bin\AnomalyDX12.exe" -replace '\\','/'
            $wd  = "$anomaly\bin" -replace '\\','/'
            $out = New-Object System.Collections.Generic.List[string]
            $inSection = $false; $added = $false
            foreach ($l in $il) {
                if ($l -match '^\[customExecutables\]') { $inSection = $true; $out.Add($l); continue }
                if ($inSection -and $l -match '^size=(\d+)\s*$') {
                    $n = [int]$Matches[1] + 1
                    $out.Add("size=$n")
                    foreach ($kv in @("arguments=", "binary=$exe", "hide=false", "ownicon=true", "steamAppID=",
                                      "title=$exeTitle", "toolbar=false", "workingDirectory=$wd")) {
                        $out.Add("$n\$kv")
                    }
                    $inSection = $false; $added = $true
                    continue
                }
                $out.Add($l)
            }
            if (-not $added) { throw "no [customExecutables] size= line" }
            $iniNew = ($out -join "`r`n") + "`r`n"
        }
    } catch {
        Warn "could not edit ModOrganizer.ini ($($_.Exception.Message))"
        $todo.Add("MO2: dropdown > <Edit...> > + > Add from file > Anomaly\bin\AnomalyDX12.exe, name it '$exeTitle'")
    }
}

# --- 9. video settings ---------------------------------------------------
# frame gen on by default only where it is native (RTX 40/50); RTX 20/30 can pick it
# in the menu through the unlock, but it may cost FPS there, so they opt in.
# Set on the first install only: a re-run never undoes your own choices
# (except MSAA, which must stay off and is checked on every run, below).
$want = [ordered]@{
    'r3_msaa'            = 'st_opt_off'
    'rs_v_sync'          = 'off'
    'r_upscaler'         = $(if ($rtx) { 'dlss' } else { 'fsr3' })
    'r_frame_generation' = $(if ($rtxFg) { 'dlss' } else { 'off' })
    'r__upscaler_camera_mv'    = '0'     # camera-MV fill off: it made the still image wobble (v0.7.1)
    'spawn_time_log'           = '0'     # per-spawn timing log off: a diagnostic, not for play (v0.7.1)
    'r__svp_adaptive_res'      = '0'     # fixed PiP target size: 1.2 rebuilt it on lens changes (stutter) (v0.7.3)
    'r__clear_models_on_unload'    = 'on'  # free the previous level's models on a map change (v0.7.3)
    'r__clear_resources_on_unload' = 'on'  # ...and its textures: map-transition crashes, VRAM/RAM growth (v0.7.3)
    # PiP scope defaults (v0.7.3): the settings the release was tested and tuned with (F11 > PiP scope)
    'r__svpscope'             = '2'            # true PiP scopes on, objective lens mode
    'r__svp_supersample'      = '1.2'          # render the scope image 1.2x, then downsample (sharper)
    'r__svp_scope_res'        = 'performance'  # scope resolution preset
    'r__svp_sharpen'          = '0.5'
    'r__svp_bloom'            = '0'
    'r__svp_cull_ssa'         = '0.'
    'r__svp_lens_shooter'     = '0'
    'r__svp_lod'              = '0.'
    'r__svp_near_blur'        = '0.02'         # soft blur of the gun near the eye while aiming a PiP scope (v0.8.0, Trohm)
    'r__svp_roll_stabilize'   = '1'
    'r__svp_skip_motionblur'  = '1'
    'r__svp_skip_ssr'         = '0'
    'r__svp_skip_volumetric'  = '1'
    'r__svp_twilight'         = '0.'
    'r__svp_lens_after_upscale' = '0'        # Post-Upscale Lens off: post chain at display size every frame costs FPS (v0.7.9, Trohm)
    'r__svp_wpn_dof'          = '0'            # no DOF while a PiP scope is aimed: SSS weapon DOF blurred the scope (v0.7.9)
    'r__light_shadow_cache'   = '384'          # static shadow cache on: still lights copy their level geometry shadow instead of redrawing it (v0.7.9)
    'mt_scheduler'            = '1'            # AI scheduler runs beside the render instead of on the main thread (v0.7.9)
}
$ltx = "$anomaly\appdata\user.ltx"
$ltxRel = 'Anomaly\appdata\user.ltx'
$ltxSet = [ordered]@{}
if (Test-Path -LiteralPath $ltx) {
    $ltxNow = [IO.File]::ReadAllLines($ltx)
    # chosen in this run, so written even where an earlier install already set them
    # Neural Rendering itself stays off until the player turns it on: it lags while it builds and is untested on Windows
    if ($amdStage) { $ltxSet['r_upscaler'] = 'fsr4' }
    # packs up to v0.8.1 test build 29 switched it on themselves, so every install switches it off (Walter, 2026-12-30)
    if ($ltxNow | Where-Object { $_ -match '^r_nnr_enable\s+[1-9]' }) { $ltxSet['r_nnr_enable'] = '0' }
    foreach ($k in $want.Keys) {
        # MSAA is not a preference (the upscaler and the night vision shaders break with it):
        # it is put back off on every run. The other settings are set once.
        if ($ltxSet.Contains($k)) { continue }
        $e = $(if ($sr.Record) { $sr.Record.keys["$ltxRel|$k"] } else { $null })
        if ($k -eq 'r3_msaa') {
            $cur = $ltxNow | Where-Object { $_ -match '^r3_msaa\s' } | Select-Object -First 1
            # also when it is already off but not recorded yet, so the uninstaller knows the original line
            if ("$cur".Trim() -ne "r3_msaa $($want[$k])" -or -not ($e -and $null -ne $e.written)) { $ltxSet[$k] = $want[$k] }
            continue
        }
        if ($e -and $null -ne $e.written) {
            # v0.8.0: packs up to v0.7.9 wrote near blur 0. Replaced once, where it is still that 0 or the old
            # engine default 1, which the new blur turns into a smear over half the scope. Other values stay.
            if ($k -eq 'r__svp_near_blur' -and "$($e.written)" -match '^r__svp_near_blur\s+0(\.0*)?$' -and
                ($ltxNow | Where-Object { $_ -match '^r__svp_near_blur\s+[01](\.0*)?\s*$' })) { $ltxSet[$k] = $want[$k] }
            # v0.8.2: its first pack wrote other scope settings (sharp lens always on). Put back once, only where they are
            # still exactly what that pack wrote. Other values stay. The lens also goes back from 1: that pack's menu
            # showed Off whatever was chosen, so a player could not see that the costly mode was on (Trohm).
            $first082 = @{ 'r__svp_lens_after_upscale' = '2'; 'r__svp_lod' = '1'; 'r__svp_cull_ssa' = '4'; 'r__svp_skip_ssr' = '1' }[$k]
            if ($first082 -and "$($e.written)" -match "^$k\s+$first082(\.0*)?\s*$" -and
                ($ltxNow | Where-Object { $_ -match "^$k\s+$(if ($k -eq 'r__svp_lens_after_upscale') { '[12]' } else { $first082 })(\.0*)?\s*$" })) { $ltxSet[$k] = $want[$k] }
            continue
        }
        $ltxSet[$k] = $want[$k]
    }
    # new PiP laser look (v0.8.1): the game saved v0.8.0's defaults in user.ltx. Replaced once, only where still that default.
    $laser = [ordered]@{ blur_strength = 18, '60.'; blur_inner = 0.15, '0.'; blur_falloff = 1.6, '0.5'; blur_boost = 1.5, '0.5'
                         dust_strength = 0.45, '2.'; flicker_strength = 1, '1.05' }
    foreach ($n in $laser.Keys) {
        $k = "r__svp_laser_$n"
        if ($sr.Record -and $sr.Record.keys["$ltxRel|$k"] -and $null -ne $sr.Record.keys["$ltxRel|$k"].written) { continue }
        $cur = $ltxNow | Where-Object { $_ -match "^$k\s+[\d.]+\s*$" } | Select-Object -First 1
        if ($cur -and [math]::Abs([double]::Parse(($cur.Trim() -split '\s+')[1], [cultureinfo]::InvariantCulture) - $laser[$n][0]) -lt 0.001) { $ltxSet[$k] = $laser[$n][1] }
    }
    # lamp and fire glow (v0.8.2): the game saved the old default 0.35 in user.ltx. Replaced once, only where still that.
    $k = 'r_rt_fog_lamps'
    if (-not ($sr.Record -and $sr.Record.keys["$ltxRel|$k"] -and $null -ne $sr.Record.keys["$ltxRel|$k"].written) -and
        ($ltxNow | Where-Object { $_ -match "^$k\s+0?\.350*\s*$" })) { $ltxSet[$k] = '0.15' }
} else {
    Warn "no user.ltx yet (game never launched) - engine defaults apply"
    $todo.Add("In game: Settings > Video: MSAA off, VSync off, upscaler DLSS (RTX) or FSR")
}

# Texture Residency on once (v0.7.3), even where the v0.7.1 installer already wrote 0 once
if ($texResMigrate -and $ltxNow) { $ltxSet['r__tex_res_budget_target'] = '80' }

# what the player is told about Texture Residency: shown before the install and again at the end
$texNote = @()
$texPackName = $installed | Where-Object { $_ -like $texPattern } | Select-Object -First 1
$texWas = $null
if ($ltxSet.Contains('r__tex_res_budget_target') -and $ltxNow) {
    $texWas = ($ltxNow | Where-Object { $_ -match '^r__tex_res_budget_target\s+(\S+)\s*$' } | Select-Object -First 1) -replace '^r__tex_res_budget_target\s+', ''
}
if ($texResMigrate) {
    $texModName = $(if ($texPackName) { $texPackName } else { '7 - Tex Residency Classes' })
    $texNote += "Texture Residency is ON by default: r__tex_res_budget_target $(if ($texWas -and $texWas.Trim() -ne '80') { "was $($texWas.Trim()), now 80" } else { '80' }), '$texModName' ticked in MO2."
    $texNote += "To turn it off: untick '$texModName' in MO2 (or MCM > Texture Residency (VRAM) > Manage VRAM off)."
}

# --- 10. checks: space, shader cache -------------------------------------
$cache = "$anomaly\appdata\shaders_cache"
$moveCache = (Test-Path -LiteralPath $cache) -and
             (-not $sr.Record -or -not $sr.Record.shaderCache.baseline -or $engineChange)
$need = 0
foreach ($p in $place) { $need += (Get-Item -LiteralPath $p.Src).Length }
foreach ($m in $modPlan) {
    if (-not $m.Zip) { continue }
    $z = [IO.Compression.ZipFile]::OpenRead($m.Zip)
    try { foreach ($en in $z.Entries) { $need += 2 * $en.Length } } finally { $z.Dispose() }   # unpacked once to stage, once in place
}
$need = [long]($need * 1.2)
$free = $null
try { $free = (New-Object IO.DriveInfo ([IO.Path]::GetPathRoot($root))).AvailableFreeSpace } catch { }

# --- summary: nothing has been changed up to here -------------------------
Head "What I will do"
$replaceN = 0; $newN = 0; $sameN = 0
foreach ($p in $place) {
    $d = Get-PlanPath $p.Rel
    if (-not (Test-Path -LiteralPath $d)) { $newN++ } elseif ((Get-Sha $d) -eq (Get-Sha $p.Src)) { $sameN++ } else { $replaceN++ }
}
if ($inst.Split) { Say "  game folders: Anomaly $anomaly, G.A.M.M.A. (MO2) $gamma" }
else { Say "  game folder : $root" }
Say "  engine files: $newN new, $replaceN replaced (yours are moved to $root\.slopray\backup first), $sameN already up to date"
Say "  MO2 mods    : $($installed -join ', ')"
if ($leftovers.Count) { Say "  removing old Slop-Ray mods: $($leftovers -join ', ')" }
if ($modlist) {
    Say "  MO2 profile : $(Split-Path (Split-Path $modlist -Parent) -Leaf) - ticks the mods above at the bottom"
    if ($unticked.Count) { Say "                unticks: $($unticked -join ', ')" }
}
if ($setup) { Say "  shaders     : setup $setup (SSS $sssFamily$(if ($atmosMod) { ", '$atmosMod'" }))" }
if ($foreignSl.Count) { Say "  Streamline  : moves $($foreignSl.Count) loose sl.*.dll from Anomaly\bin to the backup (SSS24 guide leftovers)" }
if ($strays.Count) { Say "  old archives: moves $($strays.Count) old cop$(if ($strays.Count -eq 1) { 'y' } else { 'ies' }) of the engine archive out of the game's db folder" }
if ($optiLeft.Count) {
    Say "  OptiScaler  : moves $($optiLeft.Count) leftover file(s) out of Anomaly\bin into the recovery folder, also an OptiScaler you set up yourself:"
    foreach ($o in $optiLeft) { Say "      $o" }
}
if ($foreignDb0.Count) { Say "  modded exes : unticks $(($foreignDb0 | ForEach-Object { "'$_'" }) -join ', ') (db0 for a different exe)" }
if ($iniNew) { Say "  MO2 launch  : adds '$exeTitle'" }
if ($ltxSet.Count) { Say "  user.ltx    : $(($ltxSet.Keys | ForEach-Object { "$_ $($ltxSet[$_])" }) -join ', ')" }
if ($moveCache) { Say "  shader cache: moved aside (the game rebuilds it on first launch)" }
foreach ($t in $texNote) { Say "  $t" }
if ($optiNote) { Say "  $optiNote" }
Say "  disk space  : needs about $([math]::Ceiling($need / 1MB)) MB$(if ($free) { ", $([math]::Floor($free / 1MB)) MB free" })"
if ($free -and $free -lt $need) { Bad "not enough free space on $([IO.Path]::GetPathRoot($root)) - free some and run again"; Pause-End 1 }
if ($fail -gt 0) { Bad "fix the red lines above first - nothing was changed"; Pause-End 1 }
if ($DryRun) {
    Say ""
    Say "  DRY RUN COMPLETE - nothing was changed"
    Pause-End 0
}
Say ""
if (-not (Confirm-Go "Install now?")) { Say "  Cancelled - nothing was changed."; Pause-End 1 }

# --- install: every change below is recorded and can be undone ------------
try {
    Start-Run $sr 'install' $PackVersion
} catch {
    Bad "can't write in $root ($($_.Exception.Message))."
    Say "  If the game is under Program Files, right-click the folder > Properties > Security"
    Say "  and give your user 'Modify', or move the game to a folder like C:\Games."
    Pause-End 1
}
$counts = @{}
function Put ($rel, $src, [switch]$PackMod, [switch]$Keep) {
    $a = Install-OwnedFile $sr $rel $src -PackMod:$PackMod -Keep:$Keep
    $script:counts[$a] = 1 + [int]$script:counts[$a]
}
try {
    Head "Installing engine files"
    foreach ($r in $oldAmd) { Remove-RetiredFile $sr $r }
    if ($oldAmd.Count) {
        Remove-EmptyDirs $sr "$anomaly\bin\OptiScaler" -IncludeTop
        Good "old AMD DLSS 5 files removed ($($oldAmd.Count))"
    }
    $sets = $place | Group-Object { $_.Set }
    foreach ($g in $sets) {
        $script:counts = @{}
        foreach ($p in $g.Group) { Put $p.Rel $p.Src }
        Good "$($g.Name) - $($g.Count) files hash-verified ($(($counts.Keys | Sort-Object | ForEach-Object { "$($counts[$_]) $_" }) -join ', '))"
    }
    if ($optiIni) {
        # pack ini ships DLSS 5 off; turn it on in [DlssNr] only
        $lines6 = [IO.File]::ReadAllLines($optiIni)
        $sec = ''
        for ($i = 0; $i -lt $lines6.Count; $i++) {
            $t = $lines6[$i].Trim()
            if ($t -match '^\[(.+)\]$') { $sec = $Matches[1]; continue }
            if ($sec -eq 'DlssNr' -and $t -match '^Enabled\s*=') { $lines6[$i] = 'Enabled=true'; break }
        }
        $stIni = "$($sr.Run.Dir)\stage\OptiScaler.ini"
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent $stIni))
        [IO.File]::WriteAllLines($stIni, $lines6, $utf8)
        Put 'Anomaly\bin\OptiScaler.ini' $stIni
        Good "DLSS 5 switched on in OptiScaler.ini"
    }
    if ($strays.Count) {
        Head "Moving old copies of the engine archive out of the way"
        foreach ($d in @(Move-StrayArchives $sr $strays)) { Good "$d -> $($sr.Dir)\recovery\$($sr.Run.Id)" }
    }
    if ($optiLeft.Count) {
        Head "Moving leftover OptiScaler files out of the way"
        $moved = 0
        foreach ($rel in $optiLeft) {
            try { $moved += @(Move-StrayArchives $sr @($rel)).Count }       # same journaled move to recovery
            catch {
                $leftMsg = "Could not move the old OptiScaler file $rel ($($_.Exception.Message)). Move it out of Anomaly\bin by hand."
                Warn $leftMsg; $todo.Add($leftMsg)
            }
        }
        foreach ($d in 'OptiScaler', 'D3D12_Optiscaler', 'DlssOverrides', 'plugins') {
            if ($optiLeft -like "Anomaly\bin\$d\*") { Remove-EmptyDirs $sr "$anomaly\bin\$d" -IncludeTop }
        }
        Good "$moved file(s) moved to $($sr.Dir)\recovery\$($sr.Run.Id)"
    }
    if ($foreignSl.Count) {
        Head "Moving the SSS24 guide's Streamline DLLs to the backup"
        $moved = 0
        foreach ($d in $foreignSl) {
            $a = Remove-ForeignFile $sr $d
            if ($a -eq 'moved') { $moved++ } elseif ($a -eq 'kept') { Warn "left in place (a different copy is already in the backup): $d" }
        }
        Good "$moved loose Streamline DLLs moved to $($sr.Dir)\backup\Anomaly\bin"
    }
    if ($doOpti -and (Test-Path -LiteralPath "$anomaly\bin\OptiScaler\nvfp4")) {
        # left behind by the 0.7.x packs; F5 no longer uses it (F5 DOES use nvngx.dll_dlssnr.dll)
        [void](Remove-OwnedTree $sr 'Anomaly\bin\OptiScaler\nvfp4' -RemoveTop)
        Say "  removed what was ours in obsolete OptiScaler\nvfp4"
    }

    Head "Unpacking MO2 mods"
    foreach ($m in $modPlan) {
        $stage = "$($sr.Run.Dir)\stage\mods\$($m.Name)"
        [void][IO.Directory]::CreateDirectory($stage)
        if ($m.Zip) {
            [IO.Compression.ZipFile]::ExtractToDirectory($m.Zip, $stage)
            if ($m.Only) {       # only the files made from the player's version
                foreach ($f in @(Get-ChildItem -LiteralPath "$stage\gamedata" -Recurse -File)) {
                    if (-not $m.Only[$f.FullName.Substring($stage.Length).TrimStart('\')]) { [IO.File]::Delete($f.FullName) }
                }
                foreach ($g in $m.Files.Keys) {
                    [void][IO.Directory]::CreateDirectory((Split-Path "$stage\$g"))
                    [IO.File]::WriteAllText("$stage\$g", $m.Files[$g], $latin1)
                }
                if (Test-Path -LiteralPath "$stage\versions") { [IO.Directory]::Delete("$stage\versions", $true) }
            }
        }
        else {
            [void][IO.Directory]::CreateDirectory("$stage\gamedata\shaders\r3")
            foreach ($g in $glossyFiles.Keys) {
                [IO.File]::WriteAllText("$stage\gamedata\shaders\r3\$g", $glossyFiles[$g], $utf8)   # no BOM: fxc rejects it
            }
            [IO.File]::WriteAllText("$stage\meta.ini", $glossyMeta, $utf8)
        }
        [IO.File]::WriteAllText("$stage\slopray-mod.json", "{ `"mod`": `"$($m.Name -replace '["\\]', '_')`", `"pack`": `"$PackVersion`" }`r`n", $utf8)
        $keep = @{}
        $script:counts = @{}
        foreach ($f in Get-ChildItem -LiteralPath $stage -Recurse -File) {
            $rel = "GAMMA\mods\$($m.Name)\" + $f.FullName.Substring($stage.Length).TrimStart('\')
            $keep[$rel] = $true
            Put $rel $f.FullName -PackMod
        }
        # files of ours from an older version of this mod that this one no longer ships
        [void](Remove-OwnedTree $sr "GAMMA\mods\$($m.Name)" -Except $keep)
        Good "$($m.Name) ($(($counts.Keys | Sort-Object | ForEach-Object { "$($counts[$_]) $_" }) -join ', '))"
    }
    foreach ($l in $leftovers) {
        if (Remove-OwnedTree $sr "GAMMA\mods\$l" -UnknownToRecovery -RemoveTop) { Good "removed old $l" }
        else { $dropNames[$l] = $false; Warn "old $l could not be fully removed - unticked instead" }
    }

    if ($modlist) {
        Head "Ticking the mods in MO2"
        $removedLines = @()
        $newLines = Build-Modlist
        foreach ($u in $unticked) { Say "  unticked old/conflicting: $u" }
        foreach ($r in $removedLines) { Say "  removed from list: $r" }
        $mlRel = Get-Rel $sr $modlist
        if (-not $sr.Record.modlist[$mlRel]) { $sr.Record.modlist[$mlRel] = @{} }
        $rec = $sr.Record.modlist[$mlRel]
        $before = Get-ModlistState $lines
        # older installers kept the very first modlist as modlist.txt.old: that is the real original
        $orig = $before
        if ($sr.WasNew -and (Test-Path -LiteralPath "$modlist.old")) { $orig = Get-ModlistState ([IO.File]::ReadAllLines("$modlist.old", $utf8)) }
        $after = Get-ModlistState $newLines
        $names = @($before.Keys) + @($after.Keys) | Sort-Object -Unique
        foreach ($n in $names) {
            # also lines an older installer changed (they differ from the .old original)
            if ($before[$n] -eq $after[$n] -and $orig[$n] -eq $after[$n] -and -not $installed.Contains($n)) { continue }
            if (-not $rec[$n]) { $rec[$n] = @{ baseline = $orig[$n] } }
            $rec[$n].written = $after[$n]
        }
        Set-TextFile $sr $mlRel ((@($newLines) -join "`r`n") + "`r`n")
        Good "$(@($newLines | Where-Object { $_ -match '^\+' -and $installed.Contains($_.Substring(1)) }).Count) mods ticked at the bottom of MO2's left pane"
    }

    Head "MO2 launch entry '$exeTitle'"
    if ($iniNew) {
        Set-TextFile $sr 'GAMMA\ModOrganizer.ini' $iniNew
        $sr.Record.exe = @{ file = 'GAMMA\ModOrganizer.ini'; title = $exeTitle; binary = ("$anomaly\bin\AnomalyDX12.exe" -replace '\\','/'); written = $true }
        Good "added"
    } elseif (Test-Path -LiteralPath $ini) {
        Good "already there"
        # added by an older installer? (its first ModOrganizer.ini.old has no such entry)
        if ($sr.WasNew -and (Test-Path -LiteralPath "$ini.old") -and
            -not ([IO.File]::ReadAllText("$ini.old", $utf8) -match 'Anomaly \(DX12 \+ Frame Gen\)')) {
            $sr.Record.exe = @{ file = 'GAMMA\ModOrganizer.ini'; title = $exeTitle; binary = ("$anomaly\bin\AnomalyDX12.exe" -replace '\\','/'); written = $true }
        }
    }

    Head "Video settings (user.ltx)"
    if ($ltxSet.Count) {
        $ul = New-Object System.Collections.Generic.List[string]
        $ul.AddRange([string[]][IO.File]::ReadAllLines($ltx))
        $origLtx = $ul.ToArray()
        if ($sr.WasNew -and (Test-Path -LiteralPath "$ltx.old")) { $origLtx = [IO.File]::ReadAllLines("$ltx.old") }
        foreach ($k in $ltxSet.Keys) {
            $m = @($origLtx | Where-Object { $_ -match "^$([regex]::Escape($k))\s" })
            $baseLine = $(if ($m.Count) { $m[0] } else { $null })     # $null = the key was not there
            $idx = -1
            for ($i = 0; $i -lt $ul.Count; $i++) { if ($ul[$i] -match "^$([regex]::Escape($k))\s") { $idx = $i; break } }
            $v = "$k $($ltxSet[$k])"
            if ($idx -ge 0) { $ul[$idx] = $v } else { $ul.Add($v) }
            $ek = "$ltxRel|$k"
            if (-not $sr.Record.keys[$ek]) { $sr.Record.keys[$ek] = @{ file = $ltxRel; key = $k; baseline = $baseLine } }
            $sr.Record.keys[$ek].written = $v
            Good $v
        }
        Set-TextFile $sr $ltxRel (($ul -join "`r`n") + "`r`n")
    } elseif (Test-Path -LiteralPath $ltx) { Good "already set by an earlier install - your own changes are kept" }

    Head "Shader cache"
    if ($moveCache) {
        try {
            [void](Resolve-Rel $sr 'Anomaly\appdata\shaders_cache')
            if (-not $sr.Record.shaderCache.baseline) {
                $to = "$($sr.Dir)\shaders_cache_before_slopray"
                $sr.Record.shaderCache.baseline = $to
            } else {
                $to = "$($sr.Run.Dir)\shaders_cache_old"
                $sr.Record.shaderCache.stalePending = $to
            }
            Move-DirLogged $sr $cache $to
            Good "moved aside to $to"
        } catch { Warn "could not move the shader cache ($($_.Exception.Message)) - delete Anomaly\appdata\shaders_cache by hand" }
    } else { Good "nothing to clear" }

    Head "Uninstaller"
    $tool = "$($sr.Dir)\tool"
    [void][IO.Directory]::CreateDirectory($tool)
    foreach ($f in 'SlopRay.psm1', 'uninstall.ps1', 'cleanup_backups.ps1', 'catalogue.json', 'UNINSTALL - Slop-Ray Engine.bat', 'CLEAN UP BACKUPS - Slop-Ray Engine.bat') {
        $from = "$tools\$f", "$pack\$f" | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
        if ($from) { Copy-Item -LiteralPath $from "$tool\$f" -Force }
    }
    # a game on a drive root (C:\GAMMA): Windows lets a normal user make folders there, not files.
    # The same two .bat files are in .slopray\tool, so the root copies are skipped then.
    $rootTest = "$root\.sr-write-test"
    $rootWritable = try { [IO.File]::WriteAllText($rootTest, ''); [IO.File]::Delete($rootTest); $true } catch { $false }
    if ($rootWritable) {
        foreach ($b in 'UNINSTALL - Slop-Ray Engine.bat', 'CLEAN UP BACKUPS - Slop-Ray Engine.bat') {
            if (Test-Path -LiteralPath "$tool\$b") { Put $b "$tool\$b" -Keep }
        }
        Good "'UNINSTALL - Slop-Ray Engine.bat' is in $root"
    } else {
        Good "'UNINSTALL - Slop-Ray Engine.bat' is in $tool (Windows does not allow new files in $root)"
    }

    Head "Checking the install"
    # only what THIS run placed: a file from an earlier run that this one skipped
    # (DLSS 5 last time, or OptiScaler not needed on this GPU) is not this run's job
    function Get-VerifyProblems {
        foreach ($rel in @($sr.Run.Placed.Keys)) {
            $want = $sr.Record.files[$rel].installedHash
            $p = Resolve-Rel $sr $rel
            if (-not (Test-Path -LiteralPath $p -PathType Leaf)) { "$rel is missing"; continue }
            $got = Get-Sha $p
            if ($got -ne $want) { "$rel is different (expected $($want.Substring(0,12)), found $($got.Substring(0,12)))" }
        }
    }
    $problems = @(Get-VerifyProblems)
    if ($problems.Count) { Start-Sleep -Seconds 2; $problems = @(Get-VerifyProblems) }   # one more look: antivirus scans settle
    if ($problems.Count) {
        foreach ($p in $problems) { Warn $p }
        Say "  Something changed these files right after they were copied. Usually an antivirus"
        Say "  (quarantining OptiScaler's dxgi.dll is common) or a game / MO2 still running."
        throw "$($problems.Count) installed file(s) did not verify"
    }
    Good "every file placed in this run matches its SHA-256 ($($sr.Run.Placed.Count) files)"

    # the previous moved-aside cache (from an older engine) is not kept: only
    # the one from before the first install and the newest
    $old = $sr.Record.shaderCache.stale
    if ($sr.Record.shaderCache.stalePending) { $sr.Record.shaderCache.stale = $sr.Record.shaderCache.stalePending; $sr.Record.shaderCache.Remove('stalePending') }
    if ($legacy3dss) { $sr.Record.legacy3dss = @{ backup = 'GAMMA\3DSS_backup'; mod = $(if ($tdss) { $tdss.Name } else { '' }) } }
    $sr.Record.texResOn = $true
    $sr.Record.steamCacheOff = $true
    if ($newLines) { $sr.Record.bloodDecalsOn = $true }
    Complete-Run $sr 'installed'
    if ($old -and $old -ne $sr.Record.shaderCache.stale -and $old.StartsWith("$($sr.Dir)\runs\") -and (Test-Path -LiteralPath $old)) {
        # a shader cache we moved inside our own .slopray\runs folder: regenerated data
        Get-ChildItem -LiteralPath $old -Recurse -File -Force | ForEach-Object { [IO.File]::Delete($_.FullName) }
        Remove-EmptyDirs $null $old -IncludeTop
    }
} catch {
    Bad "install failed: $($_.Exception.Message)"
    Say "  undoing what this run changed..."
    try {
        $problems = Undo-Run $sr $sr.Run.Id
        if ($problems.Count) {
            foreach ($p in $problems) { Warn $p }
            Bad "undo left $($problems.Count) thing(s) to check (above). Nothing was deleted: your originals are in $($sr.Dir)\backup"
        } else { Good "undone - your files are as they were before this run" }
    } catch {
        Bad "undo did not finish: $($_.Exception.Message)"
        Say "  Nothing was deleted. Your originals are in $($sr.Dir)\backup."
        Say "  Run the installer again: it will offer to finish undoing this run."
    }
    Pause-End 1
}

# --- done ----------------------------------------------------------------
Say ""
Say "==================================================================="
if ($fail -gt 0)  { Write-Host "  FINISHED WITH $fail PROBLEM(S) - read the red lines" -ForegroundColor Red }
else              { Write-Host "  INSTALLED" -ForegroundColor Green }
Say "==================================================================="
Say ""
# what actually happened, so "the installer didn't do X" can be checked from a screenshot
Say "SUMMARY:"
Say "  GPU: $(if ($gpu) { $gpu } else { 'unknown' })"
if ($optiNote) { Say "  $optiNote" }
$addOns = @($installed | Where-Object { $_ -like 'Add-on - *' })
Say "  add-ons: $(if ($addOns.Count) { $addOns -join ', ' } else { 'none needed' })"
Say "  MO2 mods ticked by installer: $(if ($modlist) { 'yes' } else { 'NO (tick them by hand, see below)' })"
if ($foreignSl.Count) { Say "  SSS24 guide: $($foreignSl.Count) loose Streamline DLLs moved to the backup. The uninstaller puts them back." }
foreach ($t in $texNote) { Say "  $t" }
if ($steamCacheOff.Count) { Say "  Steam Audio is off by default: unticked '$($steamCacheOff -join "', '")' (it switches Steam Audio on, costs FPS in big levels). Tick it again in MO2 to use it." }
Say "  your replaced files: $($sr.Dir)\backup (kept until you remove them)"
foreach ($n in $sr.Notes) { Warn $n }
if ($sr.Notes.Count) { Say "  recovery folder: $($sr.Dir)\recovery" }
Say "  to remove Slop-Ray again: 'UNINSTALL - Slop-Ray Engine.bat' in your GAMMA folder"
Say "  if the game crashes: send Anomaly\appdata\logs\xray_<name>.log and the"
Say "  newest file in %APPDATA%\QUARK-ENGINE\ERROR"
Say ""
Say "LEFT TO DO:"
$k = 1
foreach ($t in $todo) { if ($t.StartsWith(' ')) { Say "     $t" } else { Say "  $k. $t"; $k++ } }
Say "  $k. Model Drop 15 installed + ticked in MO2? If not: README step 1."; $k++
Say "  $k. NVIDIA App: Smooth Motion OFF for Anomaly (else DX12 crashes)."; $k++
Say "  $k. MO2 dropdown: pick 'Anomaly (DX12 + Frame Gen)' > Run."
Say "     First launch rebuilds shaders, looks frozen a few minutes. Wait."
Say ""
Say "  Texture detail: Settings > Video > Basic > Texture streaming budget (Auto by default)."
Say ""
Pause-End $(if ($fail -gt 0) { 1 } else { 0 })
