# ===========================================================================
#  Installer / uninstaller tests on FAKE GAMMA folders under %TEMP%.
#  Never touches a real install: every run gets -GamePath to its own fake.
#  Folder names carry spaces, brackets, &, !, % and a non-ASCII letter.
#     powershell -NoProfile -ExecutionPolicy Bypass -File tests\run.ps1 [-Only S7] [-Keep]
# ===========================================================================
param([string]$Only, [switch]$Keep)
$ErrorActionPreference = 'Stop'
$src  = Split-Path -Parent $PSScriptRoot
$base = "$env:TEMP\sr_tests_$(Get-Date -Format 'HHmmss')_$PID"
$weird = "S.T.A.L.K.E.R. GAMMA (" + [char]0xFC + " & !) [x] 100%"
$utf8 = New-Object System.Text.UTF8Encoding($false)
Add-Type -AssemblyName System.IO.Compression.FileSystem
$env:SLOPRAY_TEST_NO_PROCESS_CHECK = '1'
$script:passed = 0; $script:failed = New-Object System.Collections.Generic.List[string]

function W ($path, $text) {
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $path))
    [IO.File]::WriteAllText($path, $text, $utf8)
}
function T ($path) { [IO.File]::ReadAllText($path, $utf8) }
function Sha ($p) { (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash }
function Check ($cond, $what) {
    if ($cond) { $script:passed++ } else { $script:failed.Add("$($script:scenario): $what"); Write-Host "    FAIL: $what" -ForegroundColor Red }
}

# --- fixtures -----------------------------------------------------------------
function New-Zip ($zip, [hashtable]$files) {
    $tmp = "$zip.d"
    foreach ($k in $files.Keys) { W "$tmp\$k" $files[$k] }
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $zip))
    [IO.Compression.ZipFile]::CreateFromDirectory($tmp, $zip)
    Remove-Item -LiteralPath $tmp -Recurse -Force      # test scratch only
}

function New-Pack ($dir) {
    foreach ($f in 'install.ps1', 'uninstall.ps1', 'cleanup_backups.ps1', 'SlopRay.psm1',
                   'UNINSTALL - Slop-Ray Engine.bat', 'CLEAN UP BACKUPS - Slop-Ray Engine.bat') {
        [void][IO.Directory]::CreateDirectory($dir)
        Copy-Item -LiteralPath "$src\$f" "$dir\$f"
    }
    W "$dir\STEP 1 - Engine\bin\AnomalyDX11AVX.exe" 'SR dx11 v0.5.2'
    W "$dir\STEP 1 - Engine\bin\msvcp140.dll" 'vc runtime'
    W "$dir\STEP 1 - Engine\db\mods\00_modded_exes_gamedata.db0" 'SR db0 v0.5.2'
    W "$dir\STEP 7 - Frame generation\bin\AnomalyDX12.exe" 'SR dx12 v0.5.2'
    W "$dir\STEP 7 - Frame generation\bin\streamline\sl.common.dll" 'sl common'
    W "$dir\STEP 6 - OptiScaler\dxgi.dll" 'optiscaler dll'
    W "$dir\STEP 6 - OptiScaler\OptiScaler.ini" "[DlssNr]`r`nEnabled=false`r`n"
    W "$dir\STEP 6 - OptiScaler\LICENSE" 'license'
    W "$dir\STEP 6 - OptiScaler\Licenses\a.txt" 'license a'
    W "$dir\STEP 6 - OptiScaler\README.md" 'readme'
    W "$dir\STEP 6 - OptiScaler\OptiScaler\libxess.dll" 'xess'
    W "$dir\STEP 6 - OptiScaler\nvngx_dlssnr.dll" 'dlss 5 model'
    New-Zip "$dir\STEP 2 - MO2 mods\1 - Test Patch.zip" @{ 'gamedata\configs\a.ltx' = 'patch a'; 'meta.ini' = "[General]`r`nversion=1`r`n" }
    New-Zip "$dir\STEP 2 - MO2 mods\3 - Test Compat (0.721).zip" @{ 'gamedata\shaders\r3\x.ps' = 'compat 0.721' }
    New-Zip "$dir\STEP 3 - Optional\Add-on - stock Atmospherics (no RC7).zip" @{ 'gamedata\shaders\r3\ssfx.h' = 'stock atmos' }
    New-Zip "$dir\STEP 3 - Optional\Add-on - Anti-Lag for GAMMA users.zip" @{ 'gamedata\scripts\al.script' = 'anti lag' }
    # catalogue: this pack's files + an "old release" (v0.5.1)
    $old = "$dir.oldrelease"
    W "$old\dx12" 'SR dx12 v0.5.1'
    W "$old\dx11" 'SR dx11 v0.5.1'
    W "$old\compat" 'compat 0.71'
    $hashes = @{}
    foreach ($f in Get-ChildItem -LiteralPath $dir -Recurse -File) { $hashes[(Sha $f.FullName)] = $f.Name }
    foreach ($f in Get-ChildItem -LiteralPath $old -Recurse -File) { $hashes[(Sha $f.FullName)] = $f.Name }
    foreach ($z in Get-ChildItem -LiteralPath $dir -Recurse -Filter *.zip) {
        $a = [IO.Compression.ZipFile]::OpenRead($z.FullName)
        foreach ($en in $a.Entries) {
            $ms = New-Object IO.MemoryStream; $s = $en.Open(); $s.CopyTo($ms); $s.Close()
            $sha = [Security.Cryptography.SHA256]::Create()
            $hashes[(($sha.ComputeHash($ms.ToArray()) | ForEach-Object { $_.ToString('X2') }) -join '')] = $en.FullName
        }
        $a.Dispose()
    }
    $cat = @{ releases = @('test'); modNames = @('1 - Test Patch', '3 - Test Compat (0.71)', '3 - Test Compat (0.721)',
              'Add-on - stock Atmospherics (no RC7)', 'Add-on - Anti-Lag for GAMMA users'); hashes = $hashes }
    W "$dir\catalogue.json" ($cat | ConvertTo-Json -Depth 4)
}

# SSFX_ScreenSpaceReflections as SSS 23.5, pre-23.5 SSS, and Atmos/Glossy (built for 23.5) declare it
$sig235   = 'void SSFX_ScreenSpaceReflections(float2 tc, float4 P, float3 N, float4 gloss, inout float4 color, float HudMask, inout float2 noise, inout float hitdepth, uint iSample : SV_SAMPLEINDEX)'
$sigOld   = 'void SSFX_ScreenSpaceReflections(float2 tc, float4 P, float3 N, float gloss, inout float3 color, uint iSample : SV_SAMPLEINDEX)'
$sigAtmos = 'void SSFX_ScreenSpaceReflections(float2 tc, float4 P, float3 N, float4 gloss, float hemi, inout float4 color, float HudMask, inout float2 noise, inout float hitdepth, uint iSample : SV_SAMPLEINDEX)'

function New-Gamma ($root) {
    W "$root\Anomaly\bin\AnomalyDX11AVX.exe" 'GAMMA original dx11'
    W "$root\Anomaly\bin\other.dll" 'unrelated dll'
    W "$root\Anomaly\db\mods\00_modded_exes_gamedata.db0" 'GAMMA original db0'
    W "$root\Anomaly\db\other.db0" 'unrelated db'
    W "$root\Anomaly\appdata\user.ltx" "r3_msaa st_opt_4x`r`nrs_v_sync on`r`nmouse_sens 0.12`r`n"
    W "$root\Anomaly\appdata\shaders_cache\r3\x.bin" 'cache'
    W "$root\GAMMA\ModOrganizer.ini" "[General]`r`nselected_profile=@ByteArray(Test Profile)`r`n[customExecutables]`r`nsize=1`r`n1\title=Anomaly (DX11-AVX)`r`n1\binary=C:/x/AnomalyDX11AVX.exe`r`n[Settings]`r`nfoo=bar`r`n"
    W "$root\GAMMA\profiles\Test Profile\modlist.txt" "# This file was automatically generated by Mod Organizer.`r`n+My Own Mod`r`n+410- 3DSS for GAMMA`r`n+Bodycam-GAMMA-Patch-2.0.1`r`n-Disabled Mod`r`n+Anti_Lag_for_GAMMA 1.2`r`n+190- Screen Space Shaders 23 - Ascii1457`r`n"
    W "$root\GAMMA\mods\190- Screen Space Shaders 23 - Ascii1457\gamedata\shaders\r3\screenspace_reflections.h" $sig235
    W "$root\GAMMA\profiles\Other\modlist.txt" "+My Own Mod`r`n"
    W "$root\GAMMA\mods\My Own Mod\gamedata\a.ltx" 'mine'
    W "$root\GAMMA\mods\410- 3DSS for GAMMA\gamedata\configs\mod_system_3dss_dummy_scopes.ltx" '3dss 4.17'
    W "$root\GAMMA\mods\410- 3DSS for GAMMA\gamedata\configs\my_custom.ltx" 'my custom 3dss file'
    W "$root\GAMMA\mods\Bodycam-GAMMA-Patch-2.0.1\gamedata\b.ltx" 'bodycam'
    W "$root\GAMMA\mods\Anti_Lag_for_GAMMA 1.2\gamedata\c.ltx" 'antilag'
    W "$root\GAMMA\mods\Disabled Mod\gamedata\d.ltx" 'disabled'
}

function Snap ($root) {
    $h = @{}
    foreach ($f in Get-ChildItem -LiteralPath $root -Recurse -File -Force) {
        $rel = $f.FullName.Substring($root.Length + 1)
        if ($rel -like '.slopray\*') { continue }
        $h[$rel] = Sha $f.FullName
    }
    $h
}
function Compare-Snap ($a, $b) {
    $d = @()
    foreach ($k in $a.Keys) { if (-not $b.ContainsKey($k)) { $d += "-$k" } elseif ($a[$k] -ne $b[$k]) { $d += "~$k" } }
    foreach ($k in $b.Keys) { if (-not $a.ContainsKey($k)) { $d += "+$k" } }
    , $d
}

function Run ($script, $root, $extra = @()) {
    $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $script -GamePath $root -Yes @extra 2>&1 | Out-String
    $script:lastOut = $out
    $script:lastCode = $LASTEXITCODE
    if ($env:SR_TEST_VERBOSE) { Write-Host $out }
    $LASTEXITCODE
}
# no -GamePath: the installer has to find the game itself (SLOPRAY_TEST_SEARCH_ONLY limits where)
function RunFind ($script, $extra = @()) {
    $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $script -Yes @extra 2>&1 | Out-String
    $script:lastOut = $out
    $script:lastCode = $LASTEXITCODE
    if ($env:SR_TEST_VERBOSE) { Write-Host $out }
    $LASTEXITCODE
}
# MO2 writes paths as @ByteArray(...): \\ for a backslash, \xHH for each non-ASCII UTF-8 byte
function ConvertTo-QtValue ([string]$s) {
    $o = ''
    foreach ($ch in $s.ToCharArray()) {
        if ($ch -eq '\') { $o += '\\' }
        elseif ([int]$ch -lt 128) { $o += $ch }
        else { foreach ($b in $utf8.GetBytes([string]$ch)) { $o += '\x' + $b.ToString('x2') } }
    }
    "@ByteArray($o)"
}
$gpu = @('-GpuName', 'NVIDIA GeForce RTX 3060')
function Install ($s, $extra = @()) { Run "$($s.Pack)\install.ps1" $s.Root ($gpu + $extra) }
function Uninstall ($s) { Run "$($s.Root)\.slopray\tool\uninstall.ps1" $s.Root }
function Rec ($s) { Get-Content -LiteralPath "$($s.Root)\.slopray\record.json" -Raw -Encoding UTF8 | ConvertFrom-Json }

function New-Scenario ($name) {
    $script:scenario = $name
    Write-Host "  $name" -ForegroundColor Cyan
    $d = "$base\$name"
    $s = @{ Root = "$d\$weird"; Pack = "$d\pack [v0.5.2] & co" }
    New-Pack $s.Pack
    New-Gamma $s.Root
    $s
}
function Show-OnFail ($ok) { if (-not $ok) { Write-Host $script:lastOut } }

# An SSS24 setup: a player who followed the SSS24 tutorial (steps 4 to 9) on top of
# New-Gamma. See tests\SSS_REVERT_TEST_PLAN.md.
$sl      = 'sl.common.dll', 'sl.dlss.dll', 'sl.interposer.dll', 'sl.pcl.dll', 'sl.reflex.dll'
$sss23   = '190- Screen Space Shaders 23 - Ascii1457'
$sss24   = 'SSS24 my install'
$mt      = 'STALKER-Anomaly-modded-exes-MT-TEST_2026.10.11'
$patches = "GAMMA\.Grok's Modpack Installer\G.A.M.M.A\modpack_patches"
$mlRel   = 'GAMMA\profiles\Test Profile\modlist.txt'
function New-Sss24Setup ($s, [switch]$NoSss23, [switch]$OldSss23, [switch]$NoPatches) {
    $r = $s.Root; $m = "$r\GAMMA\mods"
    if ($NoSss23) { Remove-Item -LiteralPath "$m\$sss23" -Recurse -Force }     # test scratch only
    elseif ($OldSss23) { W "$m\$sss23\gamedata\shaders\r3\screenspace_reflections.h" $sigOld }
    W "$m\$sss24\gamedata\shaders\r3\screenspace_materials.h" 'sss24 materials'
    W "$m\$sss24\gamedata\scripts\demonized_sss_imgui.script" 'sss24 imgui'
    W "$m\$sss24\db\mods\ssfx_rain_footsteps.db0" 'sss24 footsteps db'
    W "$m\$mt\db\mods\00_modded_exes_gamedata.db0" 'demonized db0 2026.10.11'
    W "$r\Anomaly\bin\AnomalyDX11AVX.exe" 'SSS24 exe'
    foreach ($d in $sl) { W "$r\Anomaly\bin\$d" "sss24 sl 2.11.1 $d" }
    W "$r\Anomaly\bin\nvngx_dlss.dll" 'sss24 dlss 310.6'
    W "$r\Anomaly\gamedata\configs\x.ltx" 'player config'
    if (-not $NoPatches) {
        W "$r\$patches\gamedata\configs\x.ltx" 'gamma config'
        W "$r\$patches\gamedata\shaders\r3\combine_2_naa.ps" 'gamma combine'
        W "$r\$patches\gamedata\scripts\gamma_patch.script" 'gamma script'
        W "$r\$patches\bin\AnomalyDX11.exe" 'gamma dx11 non-avx'
    }
    W "$r\$mlRel" ("# This file was automatically generated by Mod Organizer.`r`n+My Own Mod`r`n+$mt`r`n+$sss24`r`n-$sss23`r`n" +
                   "+410- 3DSS for GAMMA`r`n+Bodycam-GAMMA-Patch-2.0.1`r`n-Disabled Mod`r`n+Anti_Lag_for_GAMMA 1.2`r`n")
    W "$r\GAMMA\profiles\Other\modlist.txt" "+My Own Mod`r`n+$sss24`r`n"
}
function ML ($s) { [IO.File]::ReadAllLines("$($s.Root)\$mlRel") }
# adds a mod line right after the header of the active profile
function Add-ModLine ($s, $line) {
    $ml = @(ML $s)
    W "$($s.Root)\$mlRel" (((@($ml[0], $line) + $ml[1..($ml.Count - 1)]) -join "`r`n") + "`r`n")
}

# allowed to differ after a full uninstall: the shader cache (moved into
# .slopray, the game rebuilds it) and the two tool .bat files we leave behind
function Assert-BackToOriginal ($pre, $root, $what) {
    $d = Compare-Snap $pre (Snap $root)
    $d = @($d | Where-Object { $_ -notlike '?Anomaly\appdata\shaders_cache\*' -and
                               $_ -ne '+UNINSTALL - Slop-Ray Engine.bat' -and $_ -ne '+CLEAN UP BACKUPS - Slop-Ray Engine.bat' })
    Check ($d.Count -eq 0) "$what (diff: $($d -join ', '))"
}

# --- scenarios -------------------------------------------------------------
$scenarios = [ordered]@{}

$scenarios['S0_dry_run'] = {
    $s = New-Scenario 'S0_dry_run'
    $pre = Snap $s.Root
    $c = Install $s @('-DryRun')
    Check ($c -eq 0) "dry run exit 0 (got $c)"
    Check ((Compare-Snap $pre (Snap $s.Root)).Count -eq 0) "dry run changed nothing"
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray")) "dry run made no .slopray folder"
}

$scenarios['S1_fresh_install'] = {
    $s = New-Scenario 'S1_fresh_install'
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $r = $s.Root
    Check ((T "$r\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'SR dx11 v0.5.2') "dx11 exe installed"
    Check ((T "$r\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'GAMMA original dx11') "original dx11 in backup"
    Check ((T "$r\.slopray\backup\Anomaly\db\mods\00_modded_exes_gamedata.db0") -eq 'GAMMA original db0') "original db0 in backup"
    Check (-not (Get-ChildItem -LiteralPath $r -Recurse -Filter *.old -Force)) "no .old files made"
    Check (-not (Test-Path -LiteralPath "$r\Anomaly\bin\LICENSE") -and -not (Test-Path -LiteralPath "$r\Anomaly\bin\Licenses")) "STEP 6 licences not copied into bin"
    Check ((T "$r\Anomaly\bin\dxgi.dll") -eq 'optiscaler dll') "OptiScaler installed (RTX 3060)"
    Check (Test-Path -LiteralPath "$r\GAMMA\mods\1 - Test Patch\slopray-mod.json") "pack mod marker written"
    $ml = [IO.File]::ReadAllLines("$r\GAMMA\profiles\Test Profile\modlist.txt")
    Check ($ml[1] -eq '+Add-on - Anti-Lag for GAMMA users' -and $ml[4] -eq '+1 - Test Patch') "pack mods at top of modlist ($($ml[1..4] -join ' | '))"
    Check ($ml -contains '-Bodycam-GAMMA-Patch-2.0.1') "conflicting mod unticked"
    Check ($ml -contains '+My Own Mod' -and $ml -contains '-Disabled Mod') "own mods untouched"
    Check ((T "$r\GAMMA\profiles\Other\modlist.txt") -eq "+My Own Mod`r`n") "other profile untouched"
    Check ((T "$r\GAMMA\ModOrganizer.ini") -match '2\\title=Anomaly \(DX12 \+ Frame Gen\)') "DX12 launch entry added"
    $ltx = T "$r\Anomaly\appdata\user.ltx"
    Check ($ltx -match 'rs_v_sync off' -and $ltx -match 'mouse_sens 0\.12') "user.ltx keys set, others kept"
    Check (Test-Path -LiteralPath "$r\.slopray\shaders_cache_before_slopray\r3\x.bin") "shader cache moved aside"
    Check (Test-Path -LiteralPath "$r\UNINSTALL - Slop-Ray Engine.bat") "uninstaller in GAMMA folder"
    Check ((Rec $s).state -eq 'installed') "record state installed"
    # nothing outside what we own changed
    $rec = Rec $s
    $owned = @{}; foreach ($p in $rec.files.PSObject.Properties) { $owned[$p.Name] = $true }
    $d = @((Compare-Snap $pre (Snap $r)) | Where-Object {
        $k = $_.Substring(1)
        -not $owned.ContainsKey($k) -and $k -notlike 'Anomaly\appdata\shaders_cache\*' -and
        $k -ne 'GAMMA\profiles\Test Profile\modlist.txt' -and $k -ne 'GAMMA\ModOrganizer.ini' -and $k -ne 'Anomaly\appdata\user.ltx' })
    Check ($d.Count -eq 0) "no unrelated file changed ($($d -join ', '))"
    $script:S1 = $s; $script:S1pre = $pre
}

$scenarios['S2_existing_reshade'] = {
    $s = New-Scenario 'S2_existing_reshade'
    W "$($s.Root)\Anomaly\bin\dxgi.dll" 'reshade, not optiscaler'
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$($s.Root)\Anomaly\bin\dxgi.dll") -eq 'reshade, not optiscaler') "foreign dxgi.dll left alone"
    Check ($script:lastOut -match 'NOT OptiScaler') "told the user why"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "back to original"
}

$scenarios['S3_upgrade_from_old_pack'] = {
    $s = New-Scenario 'S3_upgrade_from_old_pack'
    $r = $s.Root
    $pre = Snap $r     # the real original, before the old pack
    # what a v0.5.1 install left: our old files, .old originals, old mod 3
    Copy-Item -LiteralPath "$r\Anomaly\bin\AnomalyDX11AVX.exe" "$r\Anomaly\bin\AnomalyDX11AVX.exe.old"
    W "$r\Anomaly\bin\AnomalyDX11AVX.exe" 'SR dx11 v0.5.1'
    W "$r\Anomaly\bin\AnomalyDX12.exe" 'SR dx12 v0.5.1'
    W "$r\GAMMA\mods\3 - Test Compat (0.71)\gamedata\x.ps" 'compat 0.71'
    W "$r\GAMMA\mods\3 - Test Compat (0.71)\meta.ini" 'MO2 wrote this'
    $mlp = "$r\GAMMA\profiles\Test Profile\modlist.txt"
    Copy-Item -LiteralPath $mlp "$mlp.old"
    W $mlp "# This file was automatically generated by Mod Organizer.`r`n+3 - Test Compat (0.71)`r`n+My Own Mod`r`n+410- 3DSS for GAMMA`r`n-Bodycam-GAMMA-Patch-2.0.1`r`n-Disabled Mod`r`n+Anti_Lag_for_GAMMA 1.2`r`n+190- Screen Space Shaders 23 - Ascii1457`r`n"
    $ini = "$r\GAMMA\ModOrganizer.ini"
    Copy-Item -LiteralPath $ini "$ini.old"
    $exe = "$r\Anomaly\bin\AnomalyDX12.exe" -replace '\\', '/'
    W $ini ((T $ini) -replace 'size=1', "size=2`r`n2\arguments=`r`n2\binary=$exe`r`n2\hide=false`r`n2\ownicon=true`r`n2\steamAppID=`r`n2\title=Anomaly (DX12 + Frame Gen)`r`n2\toolbar=false`r`n2\workingDirectory=x")
    $ltx = "$r\Anomaly\appdata\user.ltx"
    Copy-Item -LiteralPath $ltx "$ltx.old"
    W $ltx "r3_msaa st_opt_off`r`nrs_v_sync off`r`nmouse_sens 0.12`r`nr_upscaler dlss`r`nr_frame_generation off`r`n"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$r\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'GAMMA original dx11') "adopted the .old as the original"
    Check (-not (Test-Path -LiteralPath "$r\Anomaly\bin\AnomalyDX11AVX.exe.old")) ".old moved into the backup"
    Check (-not (Test-Path -LiteralPath "$r\GAMMA\mods\3 - Test Compat (0.71)")) "old pack mod removed"
    Check ((Get-ChildItem -LiteralPath "$r\.slopray\recovery" -Recurse -Filter meta.ini).Count -eq 1) "unproven file of old mod kept in recovery"
    Check (-not ([IO.File]::ReadAllLines($mlp) -match 'Test Compat \(0\.71\)')) "old mod line removed"
    $c = Uninstall $s
    Check ($c -eq 2) "uninstall reports something to check (dx12 had no original) (got $c)"; Show-OnFail ($c -eq 2)
    Check ((T "$r\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'GAMMA original dx11') "real original dx11 back"
    Check ((T $mlp) -eq (T "$mlp.old")) "modlist back to the pre-Slop-Ray original"
    Check ((T $ini) -eq (T "$ini.old")) "ModOrganizer.ini back to original"
    Check ((T $ltx) -eq (T "$ltx.old")) "user.ltx back to original"
    Check ($script:lastOut -match 'older pack never saved your original') "dx12 reported as unknown original"
}

$scenarios['S4_install_twice'] = {
    $s = New-Scenario 'S4_install_twice'
    [void](Install $s)
    $a = Snap $s.Root; $ra = Rec $s
    $bk = @(Get-ChildItem -LiteralPath "$($s.Root)\.slopray\backup" -Recurse -File).Count
    # player changes a setting between runs
    W "$($s.Root)\Anomaly\appdata\user.ltx" ((T "$($s.Root)\Anomaly\appdata\user.ltx") -replace 'rs_v_sync off', 'rs_v_sync on')
    $c = Install $s
    Check ($c -eq 0) "second run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $d = @((Compare-Snap $a (Snap $s.Root)) | Where-Object { $_ -ne '~Anomaly\appdata\user.ltx' })
    Check ($d.Count -eq 0) "second run changed nothing ($($d -join ', '))"
    Check ((T "$($s.Root)\Anomaly\appdata\user.ltx") -match 'rs_v_sync on') "player's own setting kept on re-run"
    Check (@(Get-ChildItem -LiteralPath "$($s.Root)\.slopray\backup" -Recurse -File).Count -eq $bk) "no extra backups"
    Check (@(Get-ChildItem -LiteralPath "$($s.Root)\.slopray" -Recurse -Directory -Filter 'shaders_cache*').Count -eq 1) "shader cache not moved again"
    $rb = Rec $s
    Check ($rb.files.'Anomaly\bin\AnomalyDX11AVX.exe'.baselineHash -eq $ra.files.'Anomaly\bin\AnomalyDX11AVX.exe'.baselineHash) "baseline kept"
}

$scenarios['S5_cancelled_halfway'] = {
    $s = New-Scenario 'S5_cancelled_halfway'
    $pre = Snap $s.Root
    $env:SLOPRAY_TEST_KILL_AFTER = '7'
    $c = Install $s
    Remove-Item Env:\SLOPRAY_TEST_KILL_AFTER
    Check ($c -eq 3) "process was killed (got $c)"
    Check ((Rec $s).state -eq 'installing') "record says unfinished"
    $c = Install $s
    Check ($c -eq 0) "next run undid it (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -match 'did not finish') "told the user"
    $d = Compare-Snap $pre (Snap $s.Root)
    Check ($d.Count -eq 0) "back exactly as before ($($d -join ', '))"
    $c = Install $s
    Check ($c -eq 0 -and (Rec $s).state -eq 'installed') "then installs normally"
}

$scenarios['S6_failing_halfway'] = {
    # 3 = during the engine files, 18 = right after the modlist edit,
    # 21 = after every settings edit (while placing the uninstaller .bat)
    foreach ($n in 3, 18, 21) {
        $s = New-Scenario "S6_failing_after_$n"
        $pre = Snap $s.Root
        $env:SLOPRAY_TEST_FAIL_AFTER = "$n"
        $c = Install $s
        Remove-Item Env:\SLOPRAY_TEST_FAIL_AFTER
        Check ($c -eq 1) "failed (got $c)"; Show-OnFail ($c -eq 1)
        Check ($script:lastOut -match 'undone') "undone message"
        if ($n -ge 18) {
            $j = Get-ChildItem -LiteralPath "$($s.Root)\.slopray\runs" -Recurse -Filter journal.jsonl | Get-Content -Raw
            Check ($j -match '"op":\s*"text"') "failure came after a settings file was edited"
        }
        $d = Compare-Snap $pre (Snap $s.Root)
        Check ($d.Count -eq 0) "back exactly as before ($($d -join ', '))"
        Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray\record.json")) "no record left"
    }
}

$scenarios['S7_normal_uninstall'] = {
    $s = New-Scenario 'S7_normal_uninstall'
    $pre = Snap $s.Root
    [void](Install $s)
    $c = Uninstall $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "back to original"
    Check (Test-Path -LiteralPath "$($s.Root)\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe") "backup kept"
    Check (@(Get-ChildItem -LiteralPath "$($s.Root)\.slopray\logs" -Filter 'uninstall_report_*').Count -eq 1) "report written"
    # S15: second run
    $script:scenario = 'S15_uninstall_twice'
    $a = Snap $s.Root
    $c = Uninstall $s
    Check ($c -eq 0 -and $script:lastOut -match 'already uninstalled') "second uninstall: nothing to do"
    Check ((Compare-Snap $a (Snap $s.Root)).Count -eq 0) "second uninstall changed nothing"
    # clean-up after a complete uninstall
    $script:scenario = 'S7b_cleanup'
    $c = Run "$($s.Root)\.slopray\tool\cleanup_backups.ps1" $s.Root
    Check ($c -eq 0) "cleanup exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check (-not (Get-ChildItem -LiteralPath "$($s.Root)\.slopray\backup" -Recurse -File -ErrorAction SilentlyContinue)) "backups removed"
    Assert-BackToOriginal $pre $s.Root "cleanup changed no game file"
    # reinstall after a full uninstall + cleanup still works and backs up again
    $script:scenario = 'S7c_reinstall'
    $c = Install $s
    Check ($c -eq 0) "reinstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$($s.Root)\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'GAMMA original dx11') "original backed up again"
}

$scenarios['S8_user_modified'] = {
    $s = New-Scenario 'S8_user_modified'
    $r = $s.Root
    $pre = Snap $r
    [void](Install $s)
    W "$r\Anomaly\bin\AnomalyDX11AVX.exe" 'player patched our dx11'        # replaced file, changed: case B
    W "$r\Anomaly\bin\AnomalyDX12.exe" 'player patched our dx12'           # added file, changed: case D
    W "$r\GAMMA\mods\1 - Test Patch\gamedata\configs\a.ltx" 'player tweak' # added file, changed: case D
    W "$r\Anomaly\appdata\user.ltx" ((T "$r\Anomaly\appdata\user.ltx") -replace 'r_upscaler fsr3|r_upscaler dlss', 'r_upscaler xess')
    $c = Uninstall $s
    Check ($c -eq 2) "exit 2 = needs attention (got $c)"; Show-OnFail ($c -eq 2)
    Check ((T "$r\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'player patched our dx11') "B: changed file kept"
    Check (-not (Test-Path -LiteralPath "$r\Anomaly\bin\AnomalyDX12.exe")) "D: moved out of bin"
    Check ((Get-ChildItem -LiteralPath "$r\.slopray\recovery" -Recurse -File | Where-Object { (T $_.FullName) -eq 'player patched our dx12' }).Count -eq 1) "D: dx12 in recovery"
    Check ((Get-ChildItem -LiteralPath "$r\.slopray\recovery" -Recurse -File | Where-Object { (T $_.FullName) -eq 'player tweak' }).Count -eq 1) "D: mod tweak in recovery"
    Check ((T "$r\Anomaly\appdata\user.ltx") -match 'r_upscaler xess' -and (T "$r\Anomaly\appdata\user.ltx") -match 'rs_v_sync on') "own setting kept, ours put back"
    Check ((T "$r\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'GAMMA original dx11') "original still in backup"
    $c = Run "$r\.slopray\tool\cleanup_backups.ps1" $r
    Check ($c -eq 1 -and (Test-Path -LiteralPath "$r\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe")) "cleanup refuses after a partial uninstall"
}

$scenarios['S9_missing_backup'] = {
    $s = New-Scenario 'S9_missing_backup'
    [void](Install $s)
    [IO.File]::Delete("$($s.Root)\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe")
    $c = Uninstall $s
    Check ($c -eq 2) "exit 2 (got $c)"; Show-OnFail ($c -eq 2)
    Check ((T "$($s.Root)\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'SR dx11 v0.5.2') "E: current file left in place"
    Check ($script:lastOut -match 'backup missing or damaged') "E: reported"
    Check ((T "$($s.Root)\Anomaly\db\mods\00_modded_exes_gamedata.db0") -eq 'GAMMA original db0') "the rest still restored"
}

$scenarios['S10_corrupt_backup'] = {
    $s = New-Scenario 'S10_corrupt_backup'
    [void](Install $s)
    W "$($s.Root)\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe" 'garbage'
    $c = Uninstall $s
    Check ($c -eq 2) "exit 2 (got $c)"; Show-OnFail ($c -eq 2)
    Check ((T "$($s.Root)\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'SR dx11 v0.5.2') "E: current file not overwritten with garbage"
    Check ((T "$($s.Root)\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'garbage') "E: damaged backup not deleted"
}

$scenarios['S11_modlist_changed'] = {
    $s = New-Scenario 'S11_modlist_changed'
    $r = $s.Root
    [void](Install $s)
    $mlp = "$r\GAMMA\profiles\Test Profile\modlist.txt"
    $ml = [IO.File]::ReadAllLines($mlp)
    # player: re-orders own mods, adds a new mod, unticks one of ours
    $new = @($ml[0], '+New Mod') + ($ml[1..($ml.Count - 1)] | ForEach-Object { if ($_ -eq '+1 - Test Patch') { '-1 - Test Patch' } else { $_ } })
    $i = [array]::IndexOf($new, '+My Own Mod'); $j = [array]::IndexOf($new, '+410- 3DSS for GAMMA')
    $new[$i] = '+410- 3DSS for GAMMA'; $new[$j] = '+My Own Mod'
    W $mlp (($new -join "`r`n") + "`r`n")
    $c = Uninstall $s
    $after = [IO.File]::ReadAllLines($mlp)
    Check ($after -contains '+New Mod') "new mod line kept"
    Check ([array]::IndexOf($after, '+410- 3DSS for GAMMA') -lt [array]::IndexOf($after, '+My Own Mod')) "player's order kept"
    Check ($after -contains '+Bodycam-GAMMA-Patch-2.0.1') "mod we unticked is ticked again"
    Check (-not ($after -match 'Anti-Lag for GAMMA users|Test Compat|stock Atmospherics')) "our lines removed"
    Check ($after -contains '-1 - Test Patch' -or -not ($after -match '1 - Test Patch')) "line the player changed is not forced"
    Check ((T "$r\GAMMA\profiles\Other\modlist.txt") -eq "+My Own Mod`r`n") "other profile untouched"
}

$scenarios['S12_3dss'] = {
    $s = New-Scenario 'S12_3dss_custom_files'
    $f = "$($s.Root)\GAMMA\mods\410- 3DSS for GAMMA\gamedata\configs\my_custom.ltx"
    $h = Sha $f
    [void](Install $s); [void](Uninstall $s)
    Check ((Sha $f) -eq $h) "custom 3DSS file untouched through install + uninstall"
    $script:scenario = 'S12b_legacy_3dss_backup'
    $s = New-Scenario 'S12b_legacy_3dss_backup'
    $m = "$($s.Root)\GAMMA\mods\410- 3DSS for GAMMA"
    W "$m\gamedata\scripts\z_3dss_lens_hider.script" '5.02 merge'
    W "$($s.Root)\GAMMA\3DSS_backup\410- 3DSS for GAMMA\gamedata\scripts\lewd_lens_hider.script" '4.17'
    W "$($s.Root)\GAMMA\3DSS_backup\410- 3DSS for GAMMA\gamedata\configs\mod_system_3dss_dummy_scopes.ltx" '3dss 4.17'
    [void](Install $s)
    Check ($null -ne (Rec $s).legacy3dss) "legacy 3DSS backup recorded"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((Test-Path -LiteralPath "$m\gamedata\scripts\lewd_lens_hider.script") -and -not (Test-Path -LiteralPath "$m\gamedata\scripts\z_3dss_lens_hider.script")) "GAMMA's own 410 is back"
    Check (@(Get-ChildItem -LiteralPath "$($s.Root)\.slopray\recovery" -Recurse -Filter 'z_3dss_lens_hider.script').Count -eq 1) "5.02 merge kept in recovery"
    Check (-not (Test-Path -LiteralPath "$($s.Root)\GAMMA\3DSS_backup")) "empty 3DSS_backup removed"
}

$scenarios['S14_uninstall_interrupted'] = {
    $s = New-Scenario 'S14_uninstall_interrupted'
    $pre = Snap $s.Root
    [void](Install $s)
    $env:SLOPRAY_TEST_KILL_AFTER = '4'
    $c = Uninstall $s
    Remove-Item Env:\SLOPRAY_TEST_KILL_AFTER
    Check ($c -eq 3) "killed (got $c)"
    Check ((Rec $s).state -eq 'uninstalling') "record says unfinished"
    $c = Uninstall $s
    Check ($c -eq 0) "second run finishes (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "back to original"
}

$scenarios['S16_zip_slip_and_junction'] = {
    $s = New-Scenario 'S16_zip_escape'
    $pre = Snap $s.Root
    # a mod zip with an entry that climbs out of the mod folder
    $z = "$($s.Pack)\STEP 2 - MO2 mods\2 - Evil.zip"
    $fs = [IO.File]::Create($z); $a = New-Object IO.Compression.ZipArchive($fs, [IO.Compression.ZipArchiveMode]::Create)
    $w = New-Object IO.StreamWriter($a.CreateEntry('gamedata/ok.txt').Open()); $w.Write('ok'); $w.Close()
    $w = New-Object IO.StreamWriter($a.CreateEntry('../../../../evil.txt').Open()); $w.Write('evil'); $w.Close()
    $a.Dispose(); $fs.Close()
    $c = Install $s
    Check ($c -eq 1) "install refused (got $c)"; Show-OnFail ($c -eq 1)
    Check (-not (Get-ChildItem -LiteralPath $base -Recurse -Filter evil.txt -ErrorAction SilentlyContinue)) "nothing written outside"
    Check ((Compare-Snap $pre (Snap $s.Root)).Count -eq 0) "undone"
    $s = New-Scenario 'S16b_junction'
    $outside = "$base\outside_target"
    [void][IO.Directory]::CreateDirectory($outside)
    cmd /c mklink /J "$($s.Root)\Anomaly\bin\streamline" "$outside" | Out-Null
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 1) "install refused through a junction (got $c)"; Show-OnFail ($c -eq 1)
    Check (-not (Get-ChildItem -LiteralPath $outside -Force)) "nothing written through the junction"
    Check ((Compare-Snap $pre (Snap $s.Root)).Count -eq 0) "undone"
}

# MSAA is not a preference: the upscaler and the night vision shaders break with it, so
# every run puts it back off, while the player's other settings are still kept.
$scenarios['S18_msaa_forced_off_every_run'] = {
    $s = New-Scenario 'S18_msaa_forced_off_every_run'
    $ltxp = "$($s.Root)\Anomaly\appdata\user.ltx"
    $orig = T $ltxp
    [void](Install $s)
    Check ((T $ltxp) -match '(?m)^r3_msaa st_opt_off\s*$') "first install sets MSAA off"
    # the player (or a settings change) turns MSAA on again, and changes vsync
    W $ltxp (((T $ltxp) -replace 'r3_msaa st_opt_off', 'r3_msaa 8x') -replace 'rs_v_sync off', 'rs_v_sync on')
    $c = Install $s
    Check ($c -eq 0) "second run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $t = T $ltxp
    Check ($t -match '(?m)^r3_msaa st_opt_off\s*$') "re-run puts MSAA back off"
    Check ($t -notmatch 'r3_msaa 8x') "no 8x left"
    Check ($t -match 'rs_v_sync on' -and $t -match 'mouse_sens 0\.12') "other settings kept"
    Check ($script:lastOut -match 'r3_msaa st_opt_off') "the run says it set MSAA"
    [void](Uninstall $s)
    Check ((T $ltxp) -eq $orig) "uninstall restores the original MSAA line and user.ltx"
}

# GAMMA directly on a drive ("C:\Anomaly" + "C:\GAMMA"): the root is trimmed to "C:",
# which .NET reads as "the current directory on drive C". Reproduced with a SUBST
# drive whose root is the fake game, started from a folder on that same drive (a pack
# unzipped on the game's drive, as a double-click does).
$scenarios['S30_reverted_dlss5_then_plain'] = {
    # B3 (misterfister): "3 installed file(s) did not verify" (dxgi.dll, OptiScaler.ini,
    # nvngx_dlssnr.dll) on a re-run after reverting by hand. The earlier run had DLSS 5;
    # the re-run does not place those files at all, so they must not be checked.
    $s = New-Scenario 'S30_reverted_dlss5_then_plain'
    $c = Install $s @('-Dlss5')
    Check ($c -eq 0) "DLSS 5 install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($f in 'dxgi.dll', 'OptiScaler.ini', 'nvngx_dlssnr.dll') { [IO.File]::Delete("$($s.Root)\Anomaly\bin\$f") }
    $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'NVIDIA GeForce RTX 5080')
    Check ($c -eq 0) "plain re-run on a GPU without OptiScaler exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -notmatch 'did not verify') "no verify failure for files this run did not place"
    $c = Install $s
    Check ($c -eq 0) "plain re-run on RTX 3060 (OptiScaler, no DLSS 5) exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$($s.Root)\Anomaly\bin\dxgi.dll") -eq 'optiscaler dll') "OptiScaler placed again"
    $c = Uninstall $s
    Check ($c -eq 0 -or $c -eq 2) "uninstall runs (got $c)"; Show-OnFail ($c -eq 0 -or $c -eq 2)
    Check (-not (Test-Path -LiteralPath "$($s.Root)\Anomaly\bin\dxgi.dll")) "OptiScaler removed by uninstall"
}

$scenarios['S31_split_layout'] = {
    # B2 (jefferysteele): Anomaly in one place, the MO2 folder somewhere else; MO2's gamePath links them
    $s = New-Scenario 'S31_split_layout'
    $d = Split-Path -Parent $s.Root
    $an = "$d\Anomaly Game (" + [char]0xFC + ")"
    $mo = "$d\MO2 & stuff\GAMMA RC3"
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $mo))
    [IO.Directory]::Move("$($s.Root)\Anomaly", $an)
    [IO.Directory]::Move("$($s.Root)\GAMMA", $mo)
    [IO.Directory]::Delete($s.Root)
    W "$mo\ModOrganizer.ini" ((T "$mo\ModOrganizer.ini") -replace '\[General\]\r\n', "[General]`r`ngamePath=$(ConvertTo-QtValue $an)`r`n")
    $pre = Snap $d
    # the Anomaly folder alone: no MO2 folder next to it, so say what is missing
    $c = Run "$($s.Pack)\install.ps1" $an $gpu
    Check ($c -eq 1 -and $script:lastOut -match 'no G\.A\.M\.M\.A\. MO2 folder') "Anomaly folder alone: clear message (got $c)"; Show-OnFail ($c -eq 1)
    Check ((Compare-Snap $pre (Snap $d)).Count -eq 0) "nothing changed by the refused run"
    # the MO2 folder: its gamePath leads to Anomaly
    $c = Run "$($s.Pack)\install.ps1" $mo $gpu
    Check ($c -eq 0) "install from the MO2 folder exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$an\bin\AnomalyDX11AVX.exe") -eq 'SR dx11 v0.5.2') "engine placed in the Anomaly folder"
    Check (Test-Path -LiteralPath "$mo\mods\1 - Test Patch\gamedata\configs\a.ltx") "pack mod placed in the MO2 folder"
    Check ((T "$an\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'GAMMA original dx11') "original in the backup (logical path)"
    Check ((T "$mo\profiles\Test Profile\modlist.txt") -match '\+1 - Test Patch') "modlist ticked"
    $rec = Get-Content -LiteralPath "$an\.slopray\record.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    Check ($rec.mo2 -eq $mo -and $rec.anomaly -eq $an) "record names both folders"
    # once installed, the Anomaly folder alone is enough (the record knows the MO2 folder)
    $c = Run "$($s.Pack)\install.ps1" $an $gpu
    Check ($c -eq 0) "re-run from the Anomaly folder exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $c = Run "$an\.slopray\tool\uninstall.ps1" $an
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    # .slopray (backups, logs) stays; in this layout it lives in the Anomaly folder
    $diff = @((Compare-Snap $pre (Snap $d)) | Where-Object { $_ -notmatch 'shaders_cache|UNINSTALL - Slop-Ray|CLEAN UP BACKUPS|\\\.slopray\\' })
    Check ($diff.Count -eq 0) "both folders back to the original ($($diff -join ', '))"
}

$scenarios['S32_two_installs'] = {
    # B1 (RevRole): two GAMMA installs; never pick one silently
    $s = New-Scenario 'S32_two_installs'
    $second = "$(Split-Path -Parent $s.Root)\Second GAMMA"
    New-Gamma $second
    $env:SLOPRAY_TEST_SEARCH_ONLY = "$($s.Root);$second"
    $c = RunFind "$($s.Pack)\install.ps1" $gpu
    Check ($c -eq 1 -and $script:lastOut -match 'more than one' -and $script:lastOut -match [regex]::Escape($second)) "two found: listed and refused under -Yes (got $c)"; Show-OnFail ($c -eq 1)
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray") -and -not (Test-Path -LiteralPath "$second\.slopray")) "neither touched"
    $env:SLOPRAY_TEST_SEARCH_ONLY = "$second"
    $c = RunFind "$($s.Pack)\install.ps1" $gpu
    Check ($c -eq 0 -and (Test-Path -LiteralPath "$second\.slopray\record.json")) "one found: used without asking (got $c)"; Show-OnFail ($c -eq 0)
    Remove-Item Env:\SLOPRAY_TEST_SEARCH_ONLY
}

$scenarios['S33_no_gamma'] = {
    # B4 (jefferysteele): Anomaly but no G.A.M.M.A. MO2 folder: one clear message, before anything else
    $s = New-Scenario 'S33_no_gamma'
    Remove-Item -LiteralPath "$($s.Root)\GAMMA" -Recurse -Force      # test fixture only
    $c = Run "$($s.Pack)\install.ps1" $s.Root $gpu
    Check ($c -eq 1 -and $script:lastOut -match 'Install G\.A\.M\.M\.A\. first') "-GamePath: says install G.A.M.M.A. first (got $c)"; Show-OnFail ($c -eq 1)
    Check ($script:lastOut -notmatch 'MO2 profile|3DSS') "stops before the later steps"
    $env:SLOPRAY_TEST_SEARCH_ONLY = "$($s.Root)"
    $c = RunFind "$($s.Pack)\install.ps1" $gpu
    Check ($c -eq 1 -and $script:lastOut -match 'no G\.A\.M\.M\.A\. install found') "search: says none found (got $c)"; Show-OnFail ($c -eq 1)
    Remove-Item Env:\SLOPRAY_TEST_SEARCH_ONLY
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray")) "nothing written"
}

$scenarios['S34_model_drop_duplicate'] = {
    # B5 (Bisanch): DLTX duplicate between items_model_drop_physc_mre.ltx and _newfddaanim.ltx
    $s = New-Scenario 'S34_model_drop_duplicate'
    $r = $s.Root
    $kute = '453- Items Model Drop After Usage - Kute'
    W "$r\GAMMA\mods\Model Drop 15\gamedata\configs\items\items\items_model_drop_physc_mre.ltx" '[x]'
    W "$r\GAMMA\mods\$kute\gamedata\configs\items\items\items_model_drop_physc_newfddaanim.ltx" '[x]'
    W "$r\GAMMA\mods\xx-Drinks Compendium\gamedata\configs\items\items\items_model_drop_physc_montter_green.ltx" '[y]'
    foreach ($m in 'Model Drop 15', $kute, 'xx-Drinks Compendium') { Add-ModLine $s "+$m" }
    $c = Install $s
    Check ($c -eq 0) "install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $ml = ML $s
    Check ($ml -contains "-$kute") "453 unticked"
    Check ($ml -contains '+Model Drop 15' -and $ml -contains '+xx-Drinks Compendium') "Model Drop 15 and the 453 add-on stay ticked"
    [void](Uninstall $s)
    Check ((ML $s) -contains "+$kute") "uninstall ticks 453 again"
    # the same pair from two other mods: warn, change nothing
    $s = New-Scenario 'S34b_model_drop_other_mods'
    W "$($s.Root)\GAMMA\mods\Model Drop 15\gamedata\configs\items\items\items_model_drop_physc_mre.ltx" '[x]'
    W "$($s.Root)\GAMMA\mods\FDDA Something\gamedata\configs\items\items\items_model_drop_physc_newfddaanim.ltx" '[x]'
    foreach ($m in 'Model Drop 15', 'FDDA Something') { Add-ModLine $s "+$m" }
    $c = Install $s
    Check ($c -eq 0 -and $script:lastOut -match "both define the Model Drop sections") "warned (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains '+FDDA Something' -and (ML $s) -contains '+Model Drop 15') "nothing unticked"
}

$scenarios['S35_preflight_warnings'] = {
    # B6 (Mister Lighto, stubkan, QRsavage): warn about old PiP mods, other NVG mods and loose
    # shader files; never untick or delete them. Beef's + Better Beef's together is normal.
    $s = New-Scenario 'S35_preflight_warnings'
    $r = $s.Root
    W "$r\GAMMA\mods\Old PiP Mod\gamedata\shaders\r3\svp_hooks_inside.h" 'old pip'
    W "$r\GAMMA\mods\Real_NVGs_TEST\gamedata\shaders\r3\nightvision_gen_1.ps" 'real nvg'
    W "$r\GAMMA\mods\189- Beef's NVG - theRealBeef\gamedata\shaders\r3\nightvision_gen_1.ps" 'beef'
    W "$r\GAMMA\mods\410- 3DSS for GAMMA\gamedata\shaders\r3\scope_common.h" '3dss scope'
    W "$r\Anomaly\gamedata\shaders\r3\scope_old.ps" 'loose'
    W "$r\Anomaly\bin\ReShade.ini" 'reshade ini'
    W "$r\Anomaly\bin\reshade-shaders\Shaders\Bloom.fx" 'reshade fx'
    # a real ReShade dll (its version info is what the installer reads), from G.A.M.M.A.'s own patches when
    # this PC has them; as d3d11.dll so it does not meet the pack's OptiScaler dxgi.dll
    $rsReal ="C:\Program Files (x86)\GOG Galaxy\Games\S.T.A.L.K.E.R. GAMMA\GAMMA\.Grok's Modpack Installer\G.A.M.M.A\modpack_patches\bin\dxgi.dll"
    $rsHave = Test-Path -LiteralPath $rsReal
    if ($rsHave) { Copy-Item -LiteralPath $rsReal -Destination "$r\Anomaly\bin\d3d11.dll" }
    foreach ($m in 'Old PiP Mod', 'Real_NVGs_TEST', "189- Beef's NVG - theRealBeef") { Add-ModLine $s "+$m" }
    $pre = Snap $r
    $c = Install $s
    Check ($c -eq 0) "install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $o = $script:lastOut
    Check ($o -match "'Old PiP Mod' ships old bodycam/PiP shaders") "warns about the old PiP mod"
    Check ($o -match "'Real_NVGs_TEST' replaces the night vision") "warns about the other NVG mod"
    Check ($o -notmatch "'189- Beef's NVG - theRealBeef' replaces") "no warning for Beef's NVG"
    Check ($o -notmatch "'410- 3DSS for GAMMA' ships") "no warning for 3DSS's own scope shaders"
    Check ($o -match '1 loose shader file\(s\) in Anomaly') "warns about the loose file"
    $ml = ML $s
    Check ($ml -contains '+Old PiP Mod' -and $ml -contains '+Real_NVGs_TEST') "warned mods stay ticked"
    Check ((T "$r\Anomaly\gamedata\shaders\r3\scope_old.ps") -eq 'loose') "loose file left where it is"
    Check ($o -notmatch 'ReShade\.ini|reshade-shaders') "ReShade's ini and shaders alone (inert without its dll) are not warned about"
    if ($rsHave) {
        Check ($o -match 'Anomaly\\bin\\d3d11\.dll is ReShade 5\.7') "warns about a ReShade dll, named with its version"
        Check (Test-Path -LiteralPath "$r\Anomaly\bin\d3d11.dll") "the ReShade dll is left where it is"
    } else { Write-Host "  (skipped: no real ReShade dll on this PC for the dll check)" }
    Check ((T "$r\Anomaly\bin\ReShade.ini") -eq 'reshade ini' -and (Test-Path -LiteralPath "$r\Anomaly\bin\reshade-shaders")) "ReShade files left where they are"
}

$scenarios['S36_optiscaler_and_gpu_choice'] = {
    # one OptiScaler version in STEP 6; Standard / DLSS 5 / AMD .bat
    $s = New-Scenario 'S36_optiscaler_and_gpu_choice'
    $bin = "$($s.Root)\Anomaly\bin"; $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
    $amd = 'AMD Radeon RX 9070 XT'
    $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', $amd, '-Dlss5')
    Check ($c -eq 1 -and $script:lastOut -match 'DLSS 5 needs an NVIDIA RTX card' -and -not (Test-Path -LiteralPath "$($s.Root)\.slopray")) "DLSS 5 on an AMD card: clear stop, nothing written (got $c)"
    $c = Install $s @('-Dlss5')
    Check ($c -eq 0 -and (T "$bin\OptiScaler.ini") -match '(?m)^Enabled=true' -and (Test-Path -LiteralPath "$bin\nvngx_dlssnr.dll")) "DLSS 5 on RTX: model placed, switched on (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -match 'OptiScaler F5 0\.1\.38' -and $script:lastOut -notmatch 'ReShade') "the run says which version, no ReShade warning"
    W "$($s.Pack)\STEP 6 - OptiScaler\dxgi.dll" 'optiscaler newer'
    $c = Install $s
    Check ($c -eq 0 -and (T "$bin\dxgi.dll") -eq 'optiscaler newer') "a pack with another version swaps it (got $c)"; Show-OnFail ($c -eq 0)
    Check (-not (Get-ChildItem -LiteralPath "$($s.Root)\.slopray\recovery" -Recurse -Filter 'dxgi.dll' -ErrorAction SilentlyContinue)) "swapping never treats our own dxgi.dll as yours"
    $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', $amd, '-Amd')
    Check ($c -eq 0 -and $script:lastOut -match 'from an earlier install is still') "OptiScaler left from before is named (got $c)"; Show-OnFail ($c -eq 0)
    $c = Uninstall $s
    Check (-not (Test-Path -LiteralPath "$bin\dxgi.dll")) "uninstall removes OptiScaler (got $c)"
    foreach ($g in $amd, 'AMD Radeon(TM) Graphics / NVIDIA GeForce RTX 3060') {
        $s = New-Scenario "S36_amd_$($g.Length)"
        $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', $g, '-Amd')
        $l = T "$($s.Root)\Anomaly\appdata\user.ltx"
        Check ($c -eq 0 -and $l -match '(?m)^r_upscaler fsr3' -and $l -match '(?m)^r_frame_generation off') "AMD installer: FSR, exit 0 (got $c)"; Show-OnFail ($c -eq 0)
        Check (-not (Test-Path -LiteralPath "$($s.Root)\Anomaly\bin\dxgi.dll")) "AMD installer: no OptiScaler"
        Check (($script:lastOut -match 'has an NVIDIA RTX card') -eq ($g -match 'RTX')) "RTX card in the PC is mentioned only when there is one"
    }
}

# the pack's real layout: scripts in "Installer files", .bat files beside the STEP folders
$scenarios['S91_installer_files_folder'] = {
    $s = New-Scenario 'S91_installer_files_folder'
    $pre = Snap $s.Root; $if = "$($s.Pack)\Installer files"
    [void][IO.Directory]::CreateDirectory($if)
    foreach ($f in 'install.ps1', 'uninstall.ps1', 'cleanup_backups.ps1', 'SlopRay.psm1', 'catalogue.json', 'CLEAN UP BACKUPS - Slop-Ray Engine.bat') { Move-Item -LiteralPath "$($s.Pack)\$f" "$if\$f" }
    W "$if\pack-manifest.json" ('{"files":{"STEP 6 - OptiScaler/dxgi.dll":"' + (Sha "$($s.Pack)\STEP 6 - OptiScaler\dxgi.dll") + '"}}')
    $c = Run "$if\install.ps1" $s.Root $gpu
    Check ($c -eq 0 -and $script:lastOut -match 'Pack check: every file') "installs, manifest read (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($f in 'SlopRay.psm1', 'uninstall.ps1', 'cleanup_backups.ps1', 'catalogue.json', 'UNINSTALL - Slop-Ray Engine.bat', 'CLEAN UP BACKUPS - Slop-Ray Engine.bat') {
        Check (Test-Path -LiteralPath "$($s.Root)\.slopray\tool\$f") "$f copied for the uninstaller"
    }
    Check ((Test-Path -LiteralPath "$($s.Root)\UNINSTALL - Slop-Ray Engine.bat") -and (Test-Path -LiteralPath "$($s.Root)\CLEAN UP BACKUPS - Slop-Ray Engine.bat")) "both .bat files in the GAMMA folder"
    $c = Run "$if\uninstall.ps1" $s.Root
    Check ($c -eq 0) "uninstall from the pack (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "everything back"
    foreach ($b in Get-ChildItem -LiteralPath $src -Filter 'INSTALL - *.bat') { Check ((T $b.FullName) -match 'Installer files\\install\.ps1') "$($b.Name) starts the script in Installer files" }
    Check (@(Get-ChildItem -LiteralPath $src -Filter 'INSTALL - *.bat').Count -eq 3) "three installers"
}

$scenarios['S17_game_on_drive_root'] = {
    $s = New-Scenario 'S17_game_on_drive_root'
    $used = [IO.DriveInfo]::GetDrives() | ForEach-Object { $_.Name.Substring(0, 1).ToUpper() }
    $letter = ([char[]](90..68) | Where-Object { "$_" -notin $used } | Select-Object -First 1)
    if (-not $letter) { Write-Host "    SKIP: no free drive letter for subst"; return }
    $drv = "${letter}:"
    $real = $s.Root
    Copy-Item -LiteralPath $s.Pack -Destination "$real\_pack" -Recurse
    cmd /c subst $drv "$real" | Out-Null
    try {
        $pre = Snap $real
        $log = "$base\S17_out.txt"
        $args17 = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$drv\_pack\install.ps1`"",
                    '-Yes', '-GpuName', "`"NVIDIA GeForce RTX 3060`"")      # no -GamePath: found from the pack's parent, as for a player
        # the same drive typed or passed as -GamePath ("C:\" at the prompt)
        $p = Start-Process powershell.exe -WorkingDirectory "$drv\_pack" -Wait -PassThru -NoNewWindow `
             -RedirectStandardOutput $log -ArgumentList ($args17 + @('-GamePath', $drv, '-DryRun'))
        $script:lastOut = Get-Content -LiteralPath $log -Raw
        Check ($p.ExitCode -eq 0) "-GamePath on a drive root dry run exit 0 (got $($p.ExitCode))"; Show-OnFail ($p.ExitCode -eq 0)
        # a real drive root lets a normal user create folders but not files (C:\ does)
        $who = "$env:USERDOMAIN\$env:USERNAME"
        icacls "$real" /deny "${who}:(WD)" | Out-Null
        $p = Start-Process powershell.exe -ArgumentList $args17 -WorkingDirectory "$drv\_pack" -Wait -PassThru `
             -NoNewWindow -RedirectStandardOutput $log
        $script:lastOut = Get-Content -LiteralPath $log -Raw
        Check ($p.ExitCode -eq 0) "install on a drive root exit 0 (got $($p.ExitCode))"; Show-OnFail ($p.ExitCode -eq 0)
        Check (Test-Path -LiteralPath "$real\.slopray\tool\UNINSTALL - Slop-Ray Engine.bat") "the uninstaller bat is in .slopray\tool"
        Check (Test-Path -LiteralPath "$real\.slopray\record.json") "record lives in the game folder"
        Check (-not (Test-Path -LiteralPath "$real\_pack\.slopray")) "nothing written into the pack folder"
        Check ((T "$real\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'SR dx11 v0.5.2') "dx11 exe installed in the game folder"
        Check ((T "$real\.slopray\backup\Anomaly\bin\AnomalyDX11AVX.exe") -eq 'GAMMA original dx11') "original saved"
        $p = Start-Process powershell.exe -WorkingDirectory "$drv\_pack" -Wait -PassThru -NoNewWindow `
             -RedirectStandardOutput $log -ArgumentList @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File',
             "`"$drv\.slopray\tool\uninstall.ps1`"", '-Yes')
        $script:lastOut = Get-Content -LiteralPath $log -Raw
        Check ($p.ExitCode -eq 0) "uninstall on a drive root exit 0 (got $($p.ExitCode))"; Show-OnFail ($p.ExitCode -eq 0)
        Assert-BackToOriginal $pre $real "uninstall on a drive root restores everything"
    } finally {
        if ($who) { icacls "$real" /remove:d "$who" | Out-Null }
        cmd /c subst $drv /d | Out-Null
    }
}

# --- Shader setups A and B, no SSS revert (v0.7.8, installer/CONTEXT.md "Shader setup") ----------
# Setup A = SSS 24 + Atmospherics RC8.3 or none (current G.A.M.M.A.), B = SSS 23.5 + older Atmospherics.
# The SSS24 guide's leftovers: its loose Streamline DLLs go to the backup, demonized's MT-TEST db0 mod is
# unticked (6d); the SSS24 mod itself stays ticked.
$atmos83 = 'Atmospherics 2.69 SSS24 (renamed by player)'
$atmos82 = 'Atmospherics RC8.2 my copy'
function Add-Atmos ($s, $name, $family, [switch]$Unticked) {
    $m = "$($s.Root)\GAMMA\mods\$name\gamedata\shaders\r3"
    W "$m\pbr_brdf_character.h" "atmos $family pbr character"
    if ($family -eq 'rc83') { W "$m\atmos_rain_ripples.h" 'rc83 ripples'; W "$m\atmos_hud_mtl.h" '#define ATMOS_HUD_MS_PBR' }
    if ($family -eq 'rc82') { W "$m\atmos_hud_mtl.h" '#define ATMOS_HUD_MS_PBR'; W "$m\atmos_pbr_code.h" 'rc82' }
    if ($family -eq 'rc8') { W "$m\atmos_hud_mtl.h" 'hf4 hud' }
    Add-ModLine $s ($(if ($Unticked) { '-' } else { '+' }) + $name)
}
function Add-Glossy ($s, $name, $family) {
    $m = "$($s.Root)\GAMMA\mods\$name\gamedata"
    W "$m\scripts\monkey_gloss.script" 'glossy'
    if ($family -eq '3') { W "$m\shaders\r3\gp_debris_common.h" 'glossy 3 debris' }
    if ($family -in '3', '2.7') { W "$m\scripts\glossy_puddles_afterglow_mcm.script" 'afterglow' }
    Add-ModLine $s "+$name"
}
function Add-StockAddons ($s) {
    New-Zip "$($s.Pack)\STEP 3 - Optional\Add-on - Atmospherics RC7 users.zip" @{ 'gamedata\shaders\r3\deffer_impl_flat.ps' = 'rc7 flat' }
    New-Zip "$($s.Pack)\STEP 3 - Optional\Add-on - Atmospherics RC8.2 users.zip" @{ 'gamedata\shaders\r3\atmos_hud_mtl.h' = 'rc82 hud' }
    New-Zip "$($s.Pack)\STEP 3 - Optional\Add-on - Silencer Overheat RC8.1+ users.zip" @{ 'gamedata\shaders\r3\bc_sh_hud_flat.ps' = 'sil' }
    New-Zip "$($s.Pack)\STEP 3 - Optional\Add-on - Wearable Devices RC8.1+ users.zip" @{ 'gamedata\shaders\r3\wd_deffer_hud.h' = 'wd' }
}

$scenarios['S19_sss24_setup_kept'] = {
    $s = New-Scenario 'S19_sss24_setup_kept'
    New-Sss24Setup $s
    $r = $s.Root
    $pre = Snap $r
    $otherBefore = T "$r\GAMMA\profiles\Other\modlist.txt"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $ml = ML $s
    Check ($ml -contains "+$sss24") "SSS24 mod stays ticked"
    Check ($ml -contains "-$sss23") "SSS 23 stays unticked"
    Check ($ml -contains "-$mt") "MT-TEST db0 mod unticked"
    Check ($ml -contains '+My Own Mod' -and $ml -contains '-Disabled Mod') "own mods untouched"
    Check ((T "$r\GAMMA\profiles\Other\modlist.txt") -eq $otherBefore) "other profile untouched"
    foreach ($d in $sl) {
        Check (-not (Test-Path -LiteralPath "$r\Anomaly\bin\$d")) "$d out of bin"
        Check ((T "$r\.slopray\backup\Anomaly\bin\$d") -eq "sss24 sl 2.11.1 $d") "$d in backup"
    }
    Check ((T "$r\Anomaly\bin\streamline\sl.common.dll") -eq 'sl common') "STEP 7 streamline installed"
    Check (-not (Test-Path -LiteralPath "$r\Anomaly\gamedata\shaders\r3\combine_2_naa.ps")) "no GAMMA patch files copied (no revert)"
    Check ((T "$r\Anomaly\gamedata\configs\x.ltx") -eq 'player config') "player gamedata untouched"
    Check ($script:lastOut -match 'setup A' -and $script:lastOut -match 'loose Streamline DLLs') "summary names setup A and the DLL move"
    Check ($script:lastOut -notmatch 'switching back to SSS 23\.5') "no SSS revert"
    $rec = Rec $s
    Check ($rec.files.'Anomaly\bin\sl.interposer.dll'.installedHash -eq 'absent') "DLL move recorded"
    $owned = @{}; foreach ($p in $rec.files.PSObject.Properties) { $owned[$p.Name] = $true }
    $d = @((Compare-Snap $pre (Snap $r)) | Where-Object {
        $k = $_.Substring(1)
        -not $owned.ContainsKey($k) -and $k -notlike 'Anomaly\appdata\shaders_cache\*' -and
        $k -ne $mlRel -and $k -ne 'GAMMA\ModOrganizer.ini' -and $k -ne 'Anomaly\appdata\user.ltx' })
    Check ($d.Count -eq 0) "no unrelated file changed ($($d -join ', '))"
    $script:scenario = 'S19b_sss24_uninstall'
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $r "SSS24 setup back"
}

$scenarios['S20_sss24_dry_run'] = {
    $s = New-Scenario 'S20_sss24_dry_run'
    New-Sss24Setup $s
    $pre = Snap $s.Root
    $c = Install $s @('-DryRun')
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((Compare-Snap $pre (Snap $s.Root)).Count -eq 0) "changed nothing"
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray")) "no .slopray folder"
    Check ($script:lastOut -match 'moves 5 loose sl\.\*\.dll' -and $script:lastOut -match [regex]::Escape($mt)) "names the DLLs and the MT-TEST mod"
}

# refused: exit 1, nothing changed, says why
function Assert-Refused ($s, $pattern, $what) {
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 1) "$what : exit 1 (got $c)"; Show-OnFail ($c -eq 1)
    Check ((Compare-Snap $pre (Snap $s.Root)).Count -eq 0) "$what : nothing changed"
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray")) "$what : no .slopray folder"
    Check ($script:lastOut -match $pattern) "$what : says why"
}

$scenarios['S21_both_sss_ticked'] = {
    $s = New-Scenario 'S21_both_sss_ticked'
    New-Sss24Setup $s
    W "$($s.Root)\$mlRel" ((((ML $s) -replace "^-$([regex]::Escape($sss23))$", "+$sss23") -join "`r`n") + "`r`n")
    Assert-Refused $s 'two Screen Space Shaders versions' 'SSS 23.5 and 24 both ticked'
}

$scenarios['S22_two_sss24_mods'] = {
    $s = New-Scenario 'S22_two_sss24_mods'
    New-Sss24Setup $s
    W "$($s.Root)\GAMMA\mods\Atmos SSS24 variant\gamedata\shaders\r3\screenspace_materials.h" 'atmos sss24'
    Add-ModLine $s '+Atmos SSS24 variant'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $ml = ML $s
    Check ($ml -contains "+$sss24" -and $ml -contains '+Atmos SSS24 variant') "both SSS 24 mods stay ticked"
}

$scenarios['S23_mixed_setups_refused'] = {
    $s = New-Scenario 'S23_mixed_setups_refused'
    New-Sss24Setup $s
    Add-Atmos $s $atmos82 'rc82'
    Assert-Refused $s 'built for Screen Space Shaders 23\.5' 'SSS 24 + Atmospherics RC8.2'
    $script:scenario = 'S23b_sss23_with_rc83'
    $s = New-Scenario 'S23b_sss23_with_rc83'
    Add-Atmos $s $atmos83 'rc83'
    Assert-Refused $s 'RC8\.3, built for Screen Space Shaders 24' 'SSS 23.5 + Atmospherics RC8.3'
    $script:scenario = 'S23c_glossy3_on_sss23'
    $s = New-Scenario 'S23c_glossy3_on_sss23'
    Add-Glossy $s 'Glossy Puddles Overhaul' '3'
    Assert-Refused $s 'Glossy Puddles 3\.x, built for Screen Space Shaders 24' 'Glossy 3 + SSS 23.5'
    $script:scenario = 'S23d_old_glossy_on_rc83'
    $s = New-Scenario 'S23d_old_glossy_on_rc83'
    New-Sss24Setup $s
    Add-Atmos $s $atmos83 'rc83'
    Add-Glossy $s 'xx-Glossy Puddles 2.7' '2.7'
    Assert-Refused $s 'older than 3\.0' 'Glossy 2.7 + RC8.3'
}

$scenarios['S24_plain_gamma_no_revert'] = {
    $s = New-Scenario 'S24_plain_gamma_no_revert'
    $r = $s.Root
    W "$r\$patches\gamedata\scripts\gamma_patch.script" 'gamma script'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -match 'setup B') "SSS 23.5 = setup B"
    Check ($script:lastOut -notmatch 'Streamline DLLs') "no DLL move"
    Check (-not (Test-Path -LiteralPath "$r\Anomaly\gamedata")) "no GAMMA patch file copied"
    $ml = ML $s
    Check ($ml[1] -eq '+Add-on - Anti-Lag for GAMMA users' -and $ml[4] -eq '+1 - Test Patch' -and
           $ml -contains '-Bodycam-GAMMA-Patch-2.0.1' -and $ml -contains '+My Own Mod') "modlist as in S1"
}

$scenarios['S25_foreign_db0_mod'] = {
    $s = New-Scenario 'S25_foreign_db0_mod'
    $r = $s.Root
    W "$r\GAMMA\mods\Old modded exes\db\mods\00_modded_exes_gamedata.db0" 'old db0'
    W "$r\GAMMA\mods\Repack of ours\db\mods\00_modded_exes_gamedata.db0" 'SR db0 v0.5.2'
    Add-ModLine $s '+Old modded exes'
    Add-ModLine $s '+Repack of ours'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $ml = ML $s
    Check ($ml -contains '-Old modded exes') "foreign db0 mod unticked"
    Check ($ml -contains '+Repack of ours') "mod with our own db0 kept"
    [void](Uninstall $s)
    Check ((ML $s) -contains '+Old modded exes') "uninstall ticks it again"
}

$scenarios['S26_sss24_install_twice'] = {
    $s = New-Scenario 'S26_sss24_install_twice'
    New-Sss24Setup $s
    $pre = Snap $s.Root
    [void](Install $s)
    $c = Install $s
    Check ($c -eq 0) "second run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -notmatch 'Streamline DLLs') "nothing left to move"
    Check ((ML $s) -contains "+$sss24") "SSS24 still ticked"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "SSS24 setup back after two installs"
}

# A player an older Slop-Ray (v0.7.7) switched from SSS24 to SSS 23.5 updates to this one: setup B is kept
# (SSS 23.5 works), nothing of the old switch is redone or lost, and this uninstaller still brings the
# SSS24 setup back from the old record. The v0.7.7 scripts come from git (tests\old_v077\).
$scenarios['S27_upgrade_after_old_revert'] = {
    $old = "$src\tests\old_v077"
    if (-not (Test-Path -LiteralPath "$old\install.ps1")) { Check $false "old v0.7.7 scripts in tests\old_v077 (run tests\get_old_v077.ps1)"; return }
    $s = New-Scenario 'S27_upgrade_after_old_revert'
    New-Sss24Setup $s
    $pre = Snap $s.Root
    $oldPack = "$($s.Pack).v077"
    Copy-Item -LiteralPath $s.Pack $oldPack -Recurse
    foreach ($f in 'install.ps1', 'uninstall.ps1', 'SlopRay.psm1', 'cleanup_backups.ps1') { Copy-Item -LiteralPath "$old\$f" "$oldPack\$f" -Force }
    $c = Run "$oldPack\install.ps1" $s.Root $gpu
    Check ($c -eq 0) "v0.7.7 install (with its SSS revert) exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "-$sss24" -and (ML $s) -contains "+$sss23") "v0.7.7 switched to SSS 23.5"
    $c = Install $s
    Check ($c -eq 0) "v0.7.8 install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -match 'setup B') "kept on SSS 23.5 (setup B)"
    Check ((ML $s) -contains "-$sss24" -and (ML $s) -contains "+$sss23") "the old switch is not redone or undone"
    $c = Uninstall $s
    Check ($c -eq 0) "v0.7.8 uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "SSS24 setup back after old revert + upgrade + uninstall"
}

$scenarios['S28_sss24_killed_halfway'] = {
    $s = New-Scenario 'S28_sss24_killed_halfway'
    New-Sss24Setup $s
    $pre = Snap $s.Root
    # 8 engine files (STEP 1, 7, 6 for an RTX 3060), then the DLL moves: dies after 2 of them
    $env:SLOPRAY_TEST_KILL_AFTER = '10'
    $c = Install $s
    Remove-Item Env:\SLOPRAY_TEST_KILL_AFTER
    Check ($c -eq 3) "killed (got $c)"
    $j = Get-ChildItem -LiteralPath "$($s.Root)\.slopray\runs" -Recurse -Filter journal.jsonl | Get-Content -Raw
    Check ($j -match 'sl\.[a-z]+\.dll' -and $j -notmatch '"op":\s*"text"') "killed inside the DLL moves, before the modlist write"
    $c = Install $s
    Check ($c -eq 0) "next run undid it (got $c)"; Show-OnFail ($c -eq 0)
    $d = Compare-Snap $pre (Snap $s.Root)
    Check ($d.Count -eq 0) "back exactly as before ($($d -join ', '))"
}

$scenarios['S29_no_sss_ticked'] = {
    $s = New-Scenario 'S29_no_sss_ticked'
    W "$($s.Root)\$mlRel" ((((ML $s) -replace "^\+$([regex]::Escape($sss23))$", "-$sss23") -join "`r`n") + "`r`n")
    Assert-Refused $s 'no Screen Space Shaders 23\.5 or 24' 'no SSS ticked'
}

$scenarios['S29b_old_sss_above_235'] = {
    $s = New-Scenario 'S29b_old_sss_above_235'
    W "$($s.Root)\GAMMA\mods\190- Screen Space Shaders latest - Ascii1457\gamedata\shaders\r3\screenspace_reflections.h" $sigOld
    Add-ModLine $s '+190- Screen Space Shaders latest - Ascii1457'     # top = highest priority
    Assert-Refused $s 'Screen Space Shaders latest' 'older SSS wins over 23.5'
}

$scenarios['S29c_old_sss_below_235_and_atmos'] = {
    $s = New-Scenario 'S29c_old_sss_below_235_and_atmos'
    $r = $s.Root
    W "$r\GAMMA\mods\190- Screen Space Shaders latest - Ascii1457\gamedata\shaders\r3\screenspace_reflections.h" $sigOld
    W "$r\GAMMA\mods\Atmos RC8\gamedata\shaders\r3\screenspace_reflections.h" $sigAtmos
    W "$r\$mlRel" (((ML $s) -join "`r`n") + "`r`n+190- Screen Space Shaders latest - Ascii1457`r`n")   # bottom = lowest priority
    Add-ModLine $s '+Atmos RC8'                                          # wins over 23.5, built for it
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -match 'setup B') "SSS 23.5 is fine (setup B)"
}

$scenarios['S68_setup_a_rc83_addons'] = {
    $s = New-Scenario 'S68_setup_a_rc83_addons'
    Add-StockAddons $s
    New-Sss24Setup $s
    Add-Atmos $s $atmos83 'rc83'
    W "$($s.Root)\GAMMA\mods\xx-Silencer Overheat\gamedata\shaders\r3\bc_sh_hud_flat.ps" 'silencer'
    W "$($s.Root)\GAMMA\mods\xx-Wearable Devices\gamedata\shaders\r3\wd_deffer_hud.h" 'wd'
    Add-ModLine $s '+xx-Silencer Overheat'
    Add-ModLine $s '+xx-Wearable Devices'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $ml = ML $s
    foreach ($a in 'Add-on - stock Atmospherics (no RC7)', 'Add-on - Atmospherics RC7 users', 'Add-on - Atmospherics RC8.2 users',
                   'Add-on - Wearable Devices RC8.1+ users') {
        Check (-not ($ml -contains "+$a")) "$a not ticked on setup A"
    }
    # RC8.3 passes SV_Position to the HUD main too: the unguarded Silencer crashed there (Trohm, v0.7.9)
    Check ($ml -contains '+Add-on - Silencer Overheat RC8.1+ users') "Silencer add-on ticked on setup A (RC8.3)"
    Check ($script:lastOut -match 'setup A: SSS 24, Atmospherics RC8\.3') "names setup A with RC8.3"
    Check ($script:lastOut -match 'not tested with') "unknown RC8.3 build named (fake file has no known hash)"
    Check ($ml -contains "+$atmos83") "Atmospherics stays ticked"
    $script:scenario = 'S68b_setup_a_no_atmos'
    $s = New-Scenario 'S68b_setup_a_no_atmos'
    Add-StockAddons $s
    New-Sss24Setup $s
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check (-not ((ML $s) -contains '+Add-on - stock Atmospherics (no RC7)')) "SSS 23 stock add-on not on SSS 24"
}

$scenarios['S69_setup_b_rc82_unchanged'] = {
    $s = New-Scenario 'S69_setup_b_rc82_unchanged'
    Add-StockAddons $s
    Add-Atmos $s $atmos82 'rc82'
    W "$($s.Root)\GAMMA\mods\xx-Silencer Overheat\gamedata\shaders\r3\bc_sh_hud_flat.ps" 'silencer'
    Add-ModLine $s '+xx-Silencer Overheat'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $ml = ML $s
    Check ($ml -contains '+Add-on - Atmospherics RC8.2 users') "RC8.2 add-on on setup B"
    Check ($ml -contains '+Add-on - Silencer Overheat RC8.1+ users') "Silencer RC8.1+ add-on on RC8.2"
    Check (-not ($ml -contains '+Add-on - stock Atmospherics (no RC7)')) "no stock add-on with RC8.2"
    Check ($script:lastOut -match 'setup B: SSS 23, Atmospherics RC8\.1 / RC8\.2') "names setup B"
}

$scenarios['S70_two_atmospherics_warns'] = {
    $s = New-Scenario 'S70_two_atmospherics_warns'
    Add-StockAddons $s
    New-Sss24Setup $s
    Add-Atmos $s 'Atmos old RC8.2 left ticked' 'rc82'
    Add-Atmos $s $atmos83 'rc83'                 # added last = top = wins
    $c = Install $s
    Check ($c -eq 0) "RC8.3 wins: exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -match 'more than one Atmospherics is ticked') "warns about two Atmospherics"
    Check ($script:lastOut -match 'setup A') "the winner decides"
}

# --- Texture Residency retired (v0.7.7) ---------------------------------------------
# Texture Streaming replaced it. Pack mod 7 is still shipped (its MCM page loads) but installed
# UNTICKED, and the installer no longer writes r__tex_res_budget_target or a "Residency ON" message.
$texMod = '7 - Tex Residency Classes'
$texKey = 'r__tex_res_budget_target'
function Add-TexResMod ($s) {
    New-Zip "$($s.Pack)\STEP 2 - MO2 mods\$texMod.zip" @{ 'gamedata\scripts\tex_residency_mcm.script' = 'mcm'; 'gamedata\configs\tex_residency.ltx' = '[default]' }
}
function Ltx ($s) { T "$($s.Root)\Anomaly\appdata\user.ltx" }
function Set-LtxTex ($s, $v) {
    $l = @([IO.File]::ReadAllLines("$($s.Root)\Anomaly\appdata\user.ltx") | Where-Object { $_ -notmatch "^$texKey\s" }) + "$texKey $v"
    W "$($s.Root)\Anomaly\appdata\user.ltx" (($l -join "`r`n") + "`r`n")
}

$scenarios['S37_texres_off_fresh_install'] = {
    $s = New-Scenario 'S37_texres_off_fresh_install'
    Add-TexResMod $s
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((Ltx $s) -notmatch "(?m)^$texKey ") "user.ltx has no $texKey written"
    Check ((ML $s) -contains "-$texMod") "mod 7 installed unticked ($((ML $s) -join ' | '))"
    Check ($script:lastOut -notmatch 'Texture Residency is ON') "no Residency ON message"
    Check ($script:lastOut -match 'Texture streaming budget') "points to the streaming budget setting"
    Check ($script:lastOut -notmatch [string][char]0x2014) "no em dash in the output"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "fresh tree back to original after uninstall"
}

# an upgrade from v0.7.3-v0.7.6: mod 7 ticked and 80 written by the old installer
$scenarios['S38_texres_unticked_on_upgrade'] = {
    $s = New-Scenario 'S38_texres_unticked_on_upgrade'
    Add-TexResMod $s
    $r = $s.Root
    $c = Install $s
    Check ($c -eq 0) "first install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Set-LtxTex $s 80
    W "$r\$mlRel" (((ML $s) -replace "^-$([regex]::Escape($texMod))$", "+$texMod") -join "`r`n") + "`r`n"
    $c = Install $s
    Check ($c -eq 0) "upgrade exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "-$texMod" -and -not ((ML $s) -contains "+$texMod")) "mod 7 unticked on upgrade"
    Check ((Ltx $s) -match "(?m)^$texKey 80\s*$") "the player's value is left alone (the engine ignores it)"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- Atmos, pack check, HAGS (v0.7.1 T2) -------------------------------------------
# The pack Atmos add-on (RC7 and RC8 both use it) and the stock one; the installer must
# never untick a player's Atmospherics mod, whatever is ticked.
$atmosRc7 = '290- Atmospherics 2.69 RC7.7 - Hippobot'
$atmosRc8 = 'xx-290- Atmospherics v2.69 RC8 Hotfix 4 - Hippobot'
$atmosAddon = 'Add-on - Atmospherics RC7 users'
function Add-AtmosMod ($s, $name) {
    W "$($s.Root)\GAMMA\mods\$name\gamedata\shaders\r3\pbr_brdf_character.h" "atmos $name"
    Add-ModLine $s "+$name"
}
function Add-AtmosAddonZip ($s) {
    New-Zip "$($s.Pack)\STEP 3 - Optional\$atmosAddon.zip" @{ 'gamedata\shaders\r3\ssfx.h' = 'rc7 atmos addon' }
}
# a manifest of the pack as built (what the pack build step writes); packs made by the other tests have none
function Add-Manifest ($s) {
    $f = [ordered]@{}
    foreach ($x in Get-ChildItem -LiteralPath $s.Pack -Recurse -File | Where-Object { $_.FullName.Substring($s.Pack.Length + 1) -like 'STEP *' } | Sort-Object FullName) {
        $f[$x.FullName.Substring($s.Pack.Length + 1).Replace('\', '/')] = Sha $x.FullName
    }
    W "$($s.Pack)\pack-manifest.json" ([ordered]@{ pack = 'test'; files = $f } | ConvertTo-Json -Depth 4)
}
# no player Atmospherics mod line was unticked (pack add-ons are not the player's mod)
function Assert-AtmosKept ($s, $names) {
    $ml = ML $s
    foreach ($n in $names) { Check ($ml -contains "+$n") "Atmos '$n' still ticked" }
    $off = @($ml | Where-Object { $_ -match '^-.*Atmospherics' -and $_ -notlike '-Add-on - *' })
    Check ($off.Count -eq 0) "no Atmospherics mod unticked ($($off -join ', '))"
}

$scenarios['S40_atmos_rc7_only'] = {
    $s = New-Scenario 'S40_atmos_rc7_only'
    Add-AtmosAddonZip $s; Add-AtmosMod $s $atmosRc7
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-AtmosKept $s @($atmosRc7)
    Check ((ML $s) -contains "+$atmosAddon") "RC7 add-on ticked"
    Check ($script:lastOut -notmatch 'both RC7 and RC8') "no both-ticked warning"
    Check ($script:lastOut -notmatch 'not recognised as RC7 or RC8') "no unrecognised-Atmos warning"
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "RC7 tree back to original after uninstall"
}

$scenarios['S41_atmos_rc8_only'] = {
    $s = New-Scenario 'S41_atmos_rc8_only'
    Add-AtmosAddonZip $s; Add-AtmosMod $s $atmosRc8
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-AtmosKept $s @($atmosRc8)
    Check ((ML $s) -contains "+$atmosAddon") "RC7 add-on (also for RC8) ticked"
    Check ($script:lastOut -notmatch 'both RC7 and RC8') "no both-ticked warning"
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "RC8 tree back to original after uninstall"
}

$scenarios['S42_atmos_rc7_and_rc8_both_ticked'] = {
    $s = New-Scenario 'S42_atmos_rc7_and_rc8_both_ticked'
    Add-AtmosAddonZip $s; Add-AtmosMod $s $atmosRc7; Add-AtmosMod $s $atmosRc8
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $o = $script:lastOut
    Check ($o -match 'more than one Atmospherics is ticked' -and $o.Contains($atmosRc7) -and $o.Contains($atmosRc8)) "warns and names both mods"
    Check ($o -match "(?s)LEFT TO DO.*more than one Atmospherics") "warning repeated in LEFT TO DO"
    Assert-AtmosKept $s @($atmosRc7, $atmosRc8)
    Check ((ML $s) -contains "+$atmosAddon") "RC7 add-on ticked"
    Check ($o -notmatch [string][char]0x2014) "no em dash in the output"
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "both-ticked tree back to original after uninstall"
}

# --- camera-MV fill off by default (v0.7.1) ----------------------------------------
# r__upscaler_camera_mv 1 made the still image wobble under DLSS/DLAA. An upgrade from an
# install that saved 1 gets 0 once; a later run keeps the player's own choice.
$scenarios['S47_camera_mv_off_once'] = {
    $s = New-Scenario 'S47_camera_mv_off_once'
    $r = $s.Root; $k = 'r__upscaler_camera_mv'
    $ltxPath = "$r\Anomaly\appdata\user.ltx"
    function Set-CamMv ($v) {
        $l = @([IO.File]::ReadAllLines($ltxPath) | Where-Object { $_ -notmatch "^$k\s" }) + "$k $v"
        W $ltxPath (($l -join "`r`n") + "`r`n")
    }
    $c = Install $s
    Check ($c -eq 0) "first install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match "(?m)^$k 0\s*$") "fresh install writes $k 0"
    Check ((T $ltxPath) -match "(?m)^spawn_time_log 0\s*$") "fresh install writes spawn_time_log 0"
    # what a v0.7 install left: 1 saved, no record entry for the key
    Set-CamMv 1
    $recPath = "$r\.slopray\record.json"
    $rec = Rec $s
    foreach ($p in @($rec.keys.PSObject.Properties | Where-Object { $_.Name -like "*|$k" })) { $rec.keys.PSObject.Properties.Remove($p.Name) }
    [IO.File]::WriteAllText($recPath, ($rec | ConvertTo-Json -Depth 8), $utf8)
    $c = Install $s
    Check ($c -eq 0) "upgrade exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match "(?m)^$k 0\s*$" -and (T $ltxPath) -notmatch "(?m)^$k 1") "upgrade replaces 1 with 0"
    # the player opts back in: a re-run leaves it alone
    Set-CamMv 1
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match "(?m)^$k 1\s*$") "re-run keeps the player's $k 1"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- PiP adaptive resolution off by default (v0.7.3) ---------------------------------
# r__svp_adaptive_res 1.2 rebuilt the scope render target on every lens-size change (stutter).
# An upgrade from an install that saved 1.2 gets 0 once; a later run keeps the player's choice.
$scenarios['S48_svp_adaptive_res_off_once'] = {
    $s = New-Scenario 'S48_svp_adaptive_res_off_once'
    $r = $s.Root; $k = 'r__svp_adaptive_res'
    $ltxPath = "$r\Anomaly\appdata\user.ltx"
    function Set-Adapt ($v) {
        $l = @([IO.File]::ReadAllLines($ltxPath) | Where-Object { $_ -notmatch "^$k\s" }) + "$k $v"
        W $ltxPath (($l -join "`r`n") + "`r`n")
    }
    $c = Install $s
    Check ($c -eq 0) "first install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match "(?m)^$k 0\s*$") "fresh install writes $k 0"
    # what a v0.7.2 install left: 1.2 saved, no record entry for the key
    Set-Adapt '1.2'
    $recPath = "$r\.slopray\record.json"
    $rec = Rec $s
    foreach ($p in @($rec.keys.PSObject.Properties | Where-Object { $_.Name -like "*|$k" })) { $rec.keys.PSObject.Properties.Remove($p.Name) }
    [IO.File]::WriteAllText($recPath, ($rec | ConvertTo-Json -Depth 8), $utf8)
    $c = Install $s
    Check ($c -eq 0) "upgrade exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match "(?m)^$k 0\s*$" -and (T $ltxPath) -notmatch "(?m)^$k 1\.2") "upgrade replaces 1.2 with 0"
    # the player opts back in: a re-run leaves it alone
    Set-Adapt '1.2'
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match "(?m)^$k 1\.2\s*$") "re-run keeps the player's $k 1.2"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- free the previous level on a map change (v0.7.3) ---------------------------------
# r__clear_models_on_unload + r__clear_resources_on_unload on for every card (map-transition
# crashes, VRAM/RAM growth). An upgrade that saved off gets on once; a later run keeps the choice.
$scenarios['S49_clear_on_unload_on_once'] = {
    $s = New-Scenario 'S49_clear_on_unload_on_once'
    $r = $s.Root; $keys = @('r__clear_models_on_unload', 'r__clear_resources_on_unload')
    $ltxPath = "$r\Anomaly\appdata\user.ltx"
    function Set-Keys ($v) {
        $l = @([IO.File]::ReadAllLines($ltxPath) | Where-Object { $_ -notmatch '^r__clear_(models|resources)_on_unload\s' })
        foreach ($k in $keys) { $l += "$k $v" }
        W $ltxPath (($l -join "`r`n") + "`r`n")
    }
    $c = Install $s
    Check ($c -eq 0) "first install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($k in $keys) { Check ((T $ltxPath) -match "(?m)^$k on\s*$") "fresh install writes $k on" }
    # what a v0.7.2 install left: off saved, no record entries for the keys
    Set-Keys 'off'
    $recPath = "$r\.slopray\record.json"
    $rec = Rec $s
    foreach ($p in @($rec.keys.PSObject.Properties | Where-Object { $_.Name -like '*|r__clear_*_on_unload' })) { $rec.keys.PSObject.Properties.Remove($p.Name) }
    [IO.File]::WriteAllText($recPath, ($rec | ConvertTo-Json -Depth 8), $utf8)
    $c = Install $s
    Check ($c -eq 0) "upgrade exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($k in $keys) { Check ((T $ltxPath) -match "(?m)^$k on\s*$" -and (T $ltxPath) -notmatch "(?m)^$k off") "upgrade replaces $k off with on" }
    # the player opts out: a re-run leaves it alone
    Set-Keys 'off'
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($k in $keys) { Check ((T $ltxPath) -match "(?m)^$k off\s*$") "re-run keeps the player's $k off" }
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- v0.7.3 T9 ------------------------------------------------------------------------
# RC8.1 / RC8.2 take their own add-on (brodrigz 0.73: their headers with the upscaler noise
# held still), not the RC7/RC8 one, and no "not recognised" warning.
$atmosRc82Addon = 'Add-on - Atmospherics RC8.2 users'
function Add-AtmosRc82AddonZip ($s) {
    New-Zip "$($s.Pack)\STEP 3 - Optional\$atmosRc82Addon.zip" @{ 'gamedata\shaders\r3\atmos_hud_mtl.h' = 'rc82 addon' }
}
function Add-AtmosRc82Mod ($s, $name) {
    Add-AtmosMod $s $name
    W "$($s.Root)\GAMMA\mods\$name\gamedata\shaders\r3\atmos_pbr_code.h" "atmos $name rc8.1+"
}
$scenarios['S50_atmos_rc82_recognised'] = {
    $s = New-Scenario 'S50_atmos_rc82_recognised'
    $rc82 = 'Atmospherics 2.69 RC8.2'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-AtmosRc82Mod $s $rc82
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-AtmosKept $s @($rc82)
    Check ((ML $s) -contains "+$atmosRc82Addon") "RC8.2 add-on ticked for RC8.2"
    Check ((ML $s) -notcontains "+$atmosAddon") "RC7/RC8 add-on not ticked for RC8.2"
    Check ($script:lastOut -notmatch 'not recognised as RC7 or RC8') "no unrecognised-Atmos warning"
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "RC8.2 tree back to original after uninstall"
}
# found by its file when the folder name says nothing, and an earlier RC7/RC8 add-on is swapped out
$scenarios['S55_atmos_rc81_by_file'] = {
    $s = New-Scenario 'S55_atmos_rc81_by_file'
    $odd = 'Hippo shaders latest'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-AtmosRc82Mod $s $odd
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$atmosRc82Addon" -and (ML $s) -notcontains "+$atmosAddon") "RC8.1+ found by atmos_pbr_code.h: RC8.2 add-on, not the RC7/RC8 one"
    # RC8 Hotfix 4 again (no atmos_pbr_code.h): back to the RC7/RC8 add-on
    Remove-Item -LiteralPath "$($s.Root)\GAMMA\mods\$odd\gamedata\shaders\r3\atmos_pbr_code.h"
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$atmosAddon" -and (ML $s) -notcontains "+$atmosRc82Addon") "back on HF4: RC7/RC8 add-on ticked, RC8.2 add-on unticked"
    $c = Uninstall $s
}

# An engine from a pack before v0.7 in Anomaly\bin = an update over saves made on it: warn.
function Add-CatalogueEntry ($s, $sha, $value) {
    $p = "$($s.Pack)\catalogue.json"
    $cat = Get-Content -LiteralPath $p -Raw -Encoding UTF8 | ConvertFrom-Json
    $cat.hashes | Add-Member -NotePropertyName $sha -NotePropertyValue $value -Force
    W $p ($cat | ConvertTo-Json -Depth 4)
}
$scenarios['S51_old_engine_save_warning'] = {
    $s = New-Scenario 'S51_old_engine_save_warning'
    $exe = "$($s.Root)\Anomaly\bin\AnomalyDX12.exe"
    W $exe 'SR dx12 v0.5.1 release build'
    Add-CatalogueEntry $s (Sha $exe) 'GAMMA v0.5.1-dev + DLSS 0.71 + Frame Gen - Full Pack.zip:GAMMA v0.5.1-dev + DLSS 0.71 + Frame Gen - Full Pack/STEP 7 - Frame generation (copy the bin folder into Anomaly)/bin/AnomalyDX12.exe'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $o = $script:lastOut
    Check ($o -match 'engine from GAMMA v0\.5\.1-dev' -and $o -match 'new game') "names the old pack and says to start a new game"
    Check ($o -match "(?s)LEFT TO DO.*engine from GAMMA v0\.5\.1-dev") "warning repeated in LEFT TO DO"
    Check ($o -notmatch [string][char]0x2014) "no em dash in the output"
    # a re-run: the engine is now this pack's, no warning
    $c = Install $s
    Check ($script:lastOut -notmatch 'engine from GAMMA v0\.') "no warning once the engine is current"
    $c = Uninstall $s
}
# A player-edited OptiScaler.ini is never lost: moved to the recovery folder, with a note.
$scenarios['S53_optiscaler_ini_edit_kept'] = {
    $s = New-Scenario 'S53_optiscaler_ini_edit_kept'
    $c = Install $s
    Check ($c -eq 0) "first install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $ini = "$($s.Root)\Anomaly\bin\OptiScaler.ini"
    W $ini "[DlssNr]`r`nEnabled=false`r`n[Mine]`r`nedited=1`r`n"
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $rec = @(Get-ChildItem -LiteralPath "$($s.Root)\.slopray" -Recurse -File -Filter 'OptiScaler.ini' | Where-Object { (T $_.FullName) -match 'edited=1' })
    Check ($rec.Count -ge 1) "the edited ini is kept under .slopray ($($rec.Count) copies)"
    Check ($script:lastOut -match 'changed by you, moved to the recovery folder: Anomaly\\bin\\OptiScaler\.ini') "the player is told where it went"
    $c = Uninstall $s
}

$scenarios['S46_atmos_unrecognised_build'] = {
    $s = New-Scenario 'S46_atmos_unrecognised_build'
    $odd = 'Atmospherics v2.69 custom'
    W "$($s.Root)\GAMMA\mods\$odd\gamedata\shaders\r3\x.h" 'custom atmos'
    Add-ModLine $s "+$odd"
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $o = $script:lastOut
    Check ($o -match "'$odd' is not recognised as Atmospherics RC7 or later" -and $o -match 'stock Atmospherics add-on') "warns, names the mod, says the stock add-on is used"
    Check ($o -match "(?s)LEFT TO DO.*not recognised as Atmospherics RC7") "warning repeated in LEFT TO DO"
    Assert-AtmosKept $s @($odd)
    Check ($o -notmatch [string][char]0x2014) "no em dash in the output"
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "unrecognised-Atmos tree back to original after uninstall"
}

$scenarios['S43_pack_check_stops_on_bad_pack'] = {
    $s = New-Scenario 'S43_pack_check_stops_on_bad_pack'
    Add-Manifest $s
    $c = Install $s @('-DryRun')
    Check ($c -eq 0 -and $script:lastOut -match 'Pack check: every file') "intact pack passes the check, also in a dry run (got $c)"; Show-OnFail ($c -eq 0)
    # a file missing (cut-off download)
    Remove-Item -LiteralPath "$($s.Pack)\STEP 7 - Frame generation\bin\streamline\sl.common.dll" -Force      # test fixture only
    $pre = Snap $s.Root
    $c = Install $s
    $o = $script:lastOut
    Check ($c -eq 1) "missing file: exit 1 (got $c)"; Show-OnFail ($c -eq 1)
    Check ($o -match 're-download the full pack' -and $o -match 'sl\.common\.dll') "says re-download and names the missing file"
    Check ($o -match 'path is too long' -and $o.Contains('C:\SlopRay')) "missing file: hints at the long-path extract and a short folder"
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray")) "nothing written"
    Check ((Compare-Snap $pre (Snap $s.Root)).Count -eq 0) "game folder unchanged"
    # files cut short (same name, different content): an engine file and a zip
    W "$($s.Pack)\STEP 7 - Frame generation\bin\streamline\sl.common.dll" 'sl common'
    W "$($s.Pack)\STEP 7 - Frame generation\bin\AnomalyDX12.exe" 'SR dx1'
    $z = "$($s.Pack)\STEP 2 - MO2 mods\1 - Test Patch.zip"
    $bytes = [IO.File]::ReadAllBytes($z); [IO.File]::WriteAllBytes($z, $bytes[0..($bytes.Length - 20)])
    $c = Install $s
    $o = $script:lastOut
    Check ($c -eq 1) "mismatched files: exit 1 (got $c)"; Show-OnFail ($c -eq 1)
    Check ($o -match 're-download the full pack' -and $o -match 'AnomalyDX12\.exe' -and $o -match '1 - Test Patch\.zip') "names the mismatched engine file and zip"
    Check ($o -notmatch 'path is too long') "damaged only: no long-path hint"
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray")) "nothing written (mismatch)"
    Check ((Compare-Snap $pre (Snap $s.Root)).Count -eq 0) "game folder unchanged (mismatch)"
}

$scenarios['S44_hags_off_warns'] = {
    $s = New-Scenario 'S44_hags_off_warns'
    foreach ($mode in '0', 'missing') {
        $env:SLOPRAY_TEST_HAGS = $mode
        try { $c = Install $s @('-DryRun') } finally { Remove-Item Env:\SLOPRAY_TEST_HAGS }
        $o = $script:lastOut
        Check ($c -eq 0) "HAGS '$mode': exit 0, warning only (got $c)"; Show-OnFail ($c -eq 0)
        Check ($o -match 'Hardware-accelerated GPU scheduling' -and $o -match 'Settings > System > Display > Graphics > Default graphics settings') "HAGS '$mode': warns with the Windows path"
        Check ($o -notmatch [string][char]0x2014) "HAGS '$mode': no em dash"
    }
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray")) "dry runs wrote nothing"
    $env:SLOPRAY_TEST_HAGS = '0'
    try { $c = Install $s } finally { Remove-Item Env:\SLOPRAY_TEST_HAGS }
    Check ($c -eq 0 -and $script:lastOut -match '(?s)LEFT TO DO.*Hardware-accelerated GPU scheduling') "real run: exit 0, repeated in LEFT TO DO (got $c)"; Show-OnFail ($c -eq 0)
}

$scenarios['S45_hags_on_quiet'] = {
    $s = New-Scenario 'S45_hags_on_quiet'
    $env:SLOPRAY_TEST_HAGS = '2'
    try { $c = Install $s @('-DryRun') } finally { Remove-Item Env:\SLOPRAY_TEST_HAGS }
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -notmatch 'Hardware-accelerated GPU scheduling') "no warning when HAGS is on"
    Check ($script:lastOut -match 'GPU scheduling \(HAGS\): on') "says it is on"
}

# --- v0.7.3 Atmos RC8.1 / RC8.2 mod checks (shader_compat matrix, 2026-11-26) ----------------
# Glossy Puddles before 2.7 replaces RC8.1+'s pbr_brdf_terrain.h with one that has no terrain_puddle
# (lmodel.h X3004 in ~90 shaders): warn and name 2.7. 2.7 ships glossy_puddles_afterglow_mcm.script.
function Add-GlossyMod ($s, $name, [switch]$V27) {
    $m = "$($s.Root)\GAMMA\mods\$name\gamedata"
    W "$m\scripts\monkey_gloss.script" 'glossy'
    W "$m\shaders\r3\deffer_impl_flat.ps" "#include `"common.h`"`r`nf_deffer main(p_flat I)`r`n{`r`n  O = pack_gbuffer(a, b, c);`r`n  return O;`r`n}`r`n"
    if ($V27) { W "$m\scripts\glossy_puddles_afterglow_mcm.script" 'glossy 2.7' }
    Add-ModLine $s "+$name"
}
$scenarios['S56_glossy_old_on_rc82'] = {
    $s = New-Scenario 'S56_glossy_old_on_rc82'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-AtmosRc82Mod $s 'Atmospherics 2.69 RC8.2'
    Add-GlossyMod $s 'Glossy Puddles v2.5'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -match "(?s)Glossy Puddles v2\.5.*2\.7") "Glossy before 2.7 on RC8.2: warns and names 2.7"
    Check ($script:lastOut -match "(?s)LEFT TO DO.*Glossy Puddles Overhaul 2\.7") "repeated in LEFT TO DO"
    Check ((ML $s) -contains '+Glossy Puddles v2.5') "nothing unticked"
    Check ($script:lastOut -notmatch [string][char]0x2014) "no em dash in the output"
    $c = Uninstall $s
}
$scenarios['S57_glossy_quiet_cases'] = {
    $s = New-Scenario 'S57_glossy_quiet_cases'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-AtmosRc82Mod $s 'Atmospherics 2.69 RC8.2'
    Add-GlossyMod $s 'Glossy Puddles Overhaul' -V27
    $c = Install $s
    Check ($c -eq 0 -and $script:lastOut -notmatch 'Glossy Puddles Overhaul 2\.7') "Glossy 2.7 on RC8.2: no warning (got $c)"; Show-OnFail ($c -eq 0)
    $c = Uninstall $s
    $s = New-Scenario 'S57b_glossy_old_on_hf4'
    Add-AtmosAddonZip $s; Add-AtmosMod $s 'xx-290- Atmospherics v2.69 RC8 Hotfix 4'
    Add-GlossyMod $s 'Glossy Puddles v2.5'
    $c = Install $s
    Check ($c -eq 0 -and $script:lastOut -notmatch 'Glossy Puddles Overhaul 2\.7') "Glossy 2.5 on RC8 HF4: no warning (got $c)"; Show-OnFail ($c -eq 0)
    $c = Uninstall $s
}
# Silencer Overheat's HUD shaders call RC8.0's 1-argument HUD main; RC8.1+ takes (I, SV_Position):
# 4 HUD shaders fail (X3013) unless 8BitCat's RC8.1 patch (or a fixed copy) wins that file.
$silOld = "f_deffer main(p_flat I,float4 bc_pixel_position:SV_Position)`r`n{`r`n    f_deffer O=bc_sh_native_surface(I);`r`n}`r`n"
$silNew = "f_deffer main(p_flat I,float4 bc_pixel_position:SV_Position)`r`n{`r`n    f_deffer O=bc_sh_native_surface(I,bc_pixel_position);`r`n}`r`n"
function Add-SilencerMod ($s, $name, $text) {
    W "$($s.Root)\GAMMA\mods\$name\gamedata\shaders\r3\bc_sh_hud_flat.ps" $text
    Add-ModLine $s "+$name"
}
$silAddon = 'Add-on - Silencer Overheat RC8.1+ users'
function Add-SilencerAddonZip ($s) {
    New-Zip "$($s.Pack)\STEP 3 - Optional\$silAddon.zip" @{ 'gamedata\shaders\r3\bc_sh_hud_flat.ps' = $silNew }
}
# Silencer: the pack's guarded copy of 8BitCat's patch is ticked on every Atmospherics (v0.7.9)
$scenarios['S58_silencer_on_rc82'] = {
    $s = New-Scenario 'S58_silencer_on_rc82'
    $atm = 'Hippo atmos'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-SilencerAddonZip $s; Add-AtmosRc82Mod $s $atm
    Add-SilencerMod $s 'xx-Silencer Overheat v1.9.1 - 8BitCat' $silOld
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$silAddon") "Silencer on RC8.2: the Silencer add-on is ticked"
    Check ((ML $s).IndexOf("+$silAddon") -lt (ML $s).IndexOf('+xx-Silencer Overheat v1.9.1 - 8BitCat')) "and wins over Silencer Overheat (higher priority)"
    Check ($script:lastOut -notmatch [string][char]0x2014) "no em dash in the output"
    # back on RC8 Hotfix 4 (no atmos_pbr_code.h): the guarded add-on stays ticked, Silencer too
    Remove-Item -LiteralPath "$($s.Root)\GAMMA\mods\$atm\gamedata\shaders\r3\atmos_pbr_code.h"
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$silAddon" -and (ML $s) -contains '+xx-Silencer Overheat v1.9.1 - 8BitCat') "back on HF4: add-on still ticked (guarded), Silencer still ticked"
    $c = Uninstall $s
    $s = New-Scenario 'S58b_silencer_on_hf4'
    Add-AtmosAddonZip $s; Add-SilencerAddonZip $s; Add-AtmosMod $s 'xx-290- Atmospherics v2.69 RC8 Hotfix 4'
    Add-SilencerMod $s 'xx-Silencer Overheat v1.9.1 - 8BitCat' $silOld
    $c = Install $s
    Check ($c -eq 0 -and (ML $s) -contains "+$silAddon") "Silencer on RC8 HF4: guarded add-on ticked (got $c)"; Show-OnFail ($c -eq 0)
    $c = Uninstall $s
    $s = New-Scenario 'S58c_rc82_no_silencer'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-SilencerAddonZip $s; Add-AtmosRc82Mod $s 'Atmospherics 2.69 RC8.2'
    $c = Install $s
    Check ($c -eq 0 -and (ML $s) -notcontains "+$silAddon") "RC8.2 without Silencer: add-on not ticked (got $c)"; Show-OnFail ($c -eq 0)
    $c = Uninstall $s
}

# Glossy Puddles 1.x ships no deffer_impl_flat.ps: nothing to merge, so no note and nothing left to do
$scenarios['S59_glossy_12_no_flat_shader'] = {
    $s = New-Scenario 'S59_glossy_12_no_flat_shader'
    $m = "$($s.Root)\GAMMA\mods\Glossy Puddles v1.2\gamedata"
    W "$m\scripts\monkey_gloss.script" 'glossy 1.2'
    W "$m\shaders\r3\deffer_terrain_high_flat_d.ps" 'glossy 1.2 terrain'
    Add-ModLine $s '+Glossy Puddles v1.2'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ($script:lastOut -notmatch 'deffer_impl_flat.ps was not found') "no 'not found' note for Glossy 1.x"
    Check ($script:lastOut -notmatch 'Glossy Puddles: install the matching zip') "no hand-install step for Glossy in LEFT TO DO"
    Check ($script:lastOut -match 'Glossy Puddles Overhaul users.*nothing to merge') "says the add-on is not needed"
    $c = Uninstall $s
}

# --- PiP scope defaults (v0.7.3): Walter's tested PiP settings, written once like the other video keys ---
$pipWant = [ordered]@{
    'r__svpscope' = '2'; 'r__svp_supersample' = '1.2'; 'r__svp_scope_res' = 'performance'; 'r__svp_sharpen' = '0.5'
    'r__svp_bloom' = '0'; 'r__svp_cull_ssa' = '0.'; 'r__svp_lens_shooter' = '0'; 'r__svp_lod' = '0.'
    'r__svp_near_blur' = '0.02'; 'r__svp_roll_stabilize' = '1'; 'r__svp_skip_motionblur' = '1'; 'r__svp_skip_ssr' = '0'
    'r__svp_skip_volumetric' = '1'; 'r__svp_twilight' = '0.'; 'r__svp_lens_after_upscale' = '0'; 'r__svp_wpn_dof' = '0'
}
$scenarios['S60_pip_defaults_once'] = {
    $s = New-Scenario 'S60_pip_defaults_once'
    $ltxPath = "$($s.Root)\Anomaly\appdata\user.ltx"
    $c = Install $s
    Check ($c -eq 0) "first install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($k in $pipWant.Keys) { Check ((T $ltxPath) -match ("(?m)^" + [regex]::Escape("$k $($pipWant[$k])") + '\s*$')) "fresh install writes $k $($pipWant[$k])" }
    # the player changes one: a re-run keeps it
    $l = @([IO.File]::ReadAllLines($ltxPath) | Where-Object { $_ -notmatch '^r__svp_supersample\s' }) + 'r__svp_supersample 2.'
    W $ltxPath (($l -join "`r`n") + "`r`n")
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match '(?m)^r__svp_supersample 2\.\s*$') "re-run keeps the player's r__svp_supersample 2."
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- v0.7.9: performance defaults, written once: the static shadow cache on and the AI scheduler beside the render ---
$scenarios['S72_perf_defaults_once'] = {
    $s = New-Scenario 'S72_perf_defaults_once'
    $ltxPath = "$($s.Root)\Anomaly\appdata\user.ltx"
    $c = Install $s
    Check ($c -eq 0) "first install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match '(?m)^r__light_shadow_cache 384\s*$') "fresh install writes r__light_shadow_cache 384"
    Check ((T $ltxPath) -match '(?m)^mt_scheduler 1\s*$') "fresh install writes mt_scheduler 1"
    # the player turns the cache off: a re-run keeps it
    $l = @([IO.File]::ReadAllLines($ltxPath) | Where-Object { $_ -notmatch '^r__light_shadow_cache\s' }) + 'r__light_shadow_cache 0'
    W $ltxPath (($l -join "`r`n") + "`r`n")
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltxPath) -match '(?m)^r__light_shadow_cache 0\s*$') "re-run keeps the player's r__light_shadow_cache 0"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- v0.7.4: Wearable Devices on Atmos RC8.1 / RC8.2 ------------------------------------------------
# WD's wd_deffer_hud.h packs the bracer / PDA without RC8.1+'s HUD material code and scale tag, so point
# lights lit them as world surfaces (dark sliding patch). The add-on's copy calls atmos_hud_hs_tag, which only
# RC8.1+ ship: ticked only for WD + RC8.1/8.2, unticked again on older Atmos.
$wdAddon = 'Add-on - Wearable Devices RC8.1+ users'
function Add-WdAddonZip ($s) {
    New-Zip "$($s.Pack)\STEP 3 - Optional\$wdAddon.zip" @{ 'gamedata\shaders\r3\wd_deffer_hud.h' = 'wd rc8.1+ hud codes' }
}
function Add-WdMod ($s, $name) {
    W "$($s.Root)\GAMMA\mods\$name\gamedata\shaders\r3\wd_deffer_hud.h" 'wd original'
    Add-ModLine $s "+$name"
}
$scenarios['S61_wd_on_rc82'] = {
    $s = New-Scenario 'S61_wd_on_rc82'
    $atm = 'Hippo atmos'; $wd = 'xx-Wearable Devices v0.9.4 - Sulik, Jeremussy, & Wiarubane'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-WdAddonZip $s; Add-AtmosRc82Mod $s $atm; Add-WdMod $s $wd
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$wdAddon") "WD on RC8.2: the WD add-on is ticked"
    Check ((ML $s).IndexOf("+$wdAddon") -lt (ML $s).IndexOf("+$wd")) "and wins over Wearable Devices"
    Remove-Item -LiteralPath "$($s.Root)\GAMMA\mods\$atm\gamedata\shaders\r3\atmos_pbr_code.h"
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -notcontains "+$wdAddon" -and (ML $s) -contains "+$wd") "back on HF4: add-on unticked, WD still ticked"
    Check ($script:lastOut -match 'Wearable Devices RC8\.1\+ users \(only for Atmospherics RC8\.1 / RC8\.2\)') "says why it was skipped"
    $c = Uninstall $s
    $s = New-Scenario 'S61b_rc82_no_wd'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-WdAddonZip $s; Add-AtmosRc82Mod $s 'Atmospherics 2.69 RC8.2'
    $c = Install $s
    Check ($c -eq 0 -and (ML $s) -notcontains "+$wdAddon") "RC8.2 without WD: add-on not ticked (got $c)"; Show-OnFail ($c -eq 0)
    $c = Uninstall $s
}

# 3DSS zoom fix (v0.7.4): GAMMA's 3DSS 4.x ZoomCalc script has a /* */ comment Lua cannot parse.
# The add-on is ticked only while the winning copy is broken; a player's own fix stays ticked.
$zoomAddon = 'Add-on - 3DSS zoom fix'
$zoomRel   = 'gamedata\scripts\zzz_mspizza_Godis_ZoomCalc.script'
function Add-ZoomAddonZip ($s) { New-Zip "$($s.Pack)\STEP 3 - Optional\$zoomAddon.zip" @{ $zoomRel = '--[[ fixed ]] return' } }
$scenarios['S62_zoomfix_broken_3dss'] = {
    $s = New-Scenario 'S62_zoomfix_broken_3dss'
    $tdss = "$($s.Root)\GAMMA\mods\410- 3DSS for GAMMA"
    Add-ZoomAddonZip $s
    W "$tdss\$zoomRel" "local a = 1`r`n/*`r`ndemo`r`n*/`r`n"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$zoomAddon") "broken 3DSS 4.x script: zoom fix add-on ticked"
    Check ((ML $s).IndexOf("+$zoomAddon") -lt (ML $s).IndexOf("+410- 3DSS for GAMMA")) "and wins over 3DSS"
    Remove-Item -LiteralPath "$tdss\$zoomRel"                               # now like 3DSS 5.x: no such script
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -notcontains "+$zoomAddon") "3DSS without the script: add-on unticked"
    Check ($script:lastOut -match '3DSS zoom fix \(your 3DSS zoom script is not broken\)') "says why it was skipped"
    # GAMMA's 3DSS 5.03 ships 4.17's broken script again: 5.x zooms its own way, so still no add-on
    W "$tdss\$zoomRel" "local a = 1`r`n/*`r`ndemo`r`n*/`r`n"
    W "$tdss\gamedata\scripts\z_3dss_reflex_lens_control.script" '-- 3DSS 5.x'
    $c = Install $s
    Check ($c -eq 0) "5.03 run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -notcontains "+$zoomAddon") "3DSS 5.03 with the broken script: add-on stays off"
    Check ($script:lastOut -match '3DSS zoom fix \(3DSS 5.x does not use it\)') "says why (5.x)"
    $c = Uninstall $s
    $s = New-Scenario 'S62b_own_zoomfix_kept'
    $own = '3DSS ZoomCalc Syntax Fix - Walter'
    Add-ZoomAddonZip $s
    W "$($s.Root)\GAMMA\mods\410- 3DSS for GAMMA\$zoomRel" "/* broken */"
    W "$($s.Root)\GAMMA\mods\$own\$zoomRel" '--[[ fixed ]]'
    Add-ModLine $s "+$own"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$own") "the player's own zoom fix stays ticked (was unticked as a conflict before v0.7.4)"
    Check ((ML $s) -notcontains "+$zoomAddon") "and the add-on is not needed on top of it"
    $c = Uninstall $s
}

# --- Patched copies of other mods' files + RE:DONE South chair fix (v0.7.7, combined in v0.8.0) ------
# Five add-ons hold 10 of the Bodycam GAMMA Patch 2.1.1 options. A file is used only while MO2 uses the original it was
# made from. The other 7 options are gone. The chair fix only while the RE:DONE South script MO2 uses is the broken v3.0.
$optPerf = 'Add-on - Script Performance'; $optHand = 'Add-on - Hand Animations'; $optSprint = 'Add-on - Sprint'
$optLand = 'Add-on - Landing and Aiming'; $optSss = 'Add-on - SSS 23 Scope Focus'
$chairAddon = 'Add-on - REDONE South chair fix'
$chairRel = 'gamedata\scripts\redone_add_objects_file_MAR.script'
$optFiles = [ordered]@{
    $optPerf   = 'scripts\guards_spawner.script', 'scripts\markers.script', 'scripts\markers_utils.script', 'scripts\perk_based_artefacts.script'
    $optHand   = 'scripts\lam2.script', 'scripts\z_beefs_nvgs.script', 'scripts\actor_effects.script'
    $optSprint = @('scripts\lower_weapon_sprint.script')
    $optLand   = 'scripts\liz_inertia_expanded.script', 'scripts\liz_inertia_expanded_mcm.script', 'scripts\camera_reanim_project.script'
    $optSss    = @('shaders\r3\depth_of_field.ps')
}
function Sha-Of ($text) { -join ([Security.Cryptography.SHA256]::Create().ComputeHash([Text.Encoding]::ASCII.GetBytes($text)) | ForEach-Object { $_.ToString('x2') }) }
# The five add-ons; in this pack's installer the first known original of each file becomes "original <rel>", and
# "older <rel>" is a second one for the camera script, with its own copy under versions\.
function Add-PatchZips ($s) {
    $f = "$($s.Pack)\install.ps1"; $t = T $f
    foreach ($k in $optFiles.Keys) {
        $h = @{}
        foreach ($rel in $optFiles[$k]) {
            $h["gamedata\$rel"] = "patched $rel"
            $re = "('$([regex]::Escape($rel))' += @\()'[0-9a-f]+'"
            Check ([regex]::Matches($t, $re).Count -eq 1) "$rel`: listed once with its originals"
            $list = "'$(Sha-Of "original $rel`n")'"
            if ($rel -like '*camera_reanim*') {
                $old = Sha-Of "older $rel`n"; $list += ", '$old'"
                $h["versions\$($old.Substring(0, 16))\gamedata\$rel"] = "patched older $rel"
            }
            if ($rel -like '*markers*') { $list = "'$((Sha-Of "original $rel`r`n").Substring(0, 16))'" }     # listed by the plain file's hash
            $t = $t -replace $re, "`$1$list"
        }
        New-Zip "$($s.Pack)\STEP 3 - Optional\$k.zip" $h
    }
    W $f $t
    New-Zip "$($s.Pack)\STEP 3 - Optional\$chairAddon.zip" @{ $chairRel = 'fixed chair'; 'gamedata\scripts\marsh_school_chair_packet.script' = 'packet' }
}
function Add-Originals ($s, $mod, $rels, $word = 'original') {
    foreach ($rel in $rels) { W "$($s.Root)\GAMMA\mods\$mod\gamedata\$rel" "$word $rel`r`n" }
    if ((ML $s) -notcontains "+$mod") { Add-ModLine $s "+$mod" }
}

$scenarios['S63_patch_addons_fit'] = {
    $s = New-Scenario 'S63_patch_addons_fit'
    New-Sss24Setup $s
    Add-PatchZips $s
    $r = $s.Root
    Add-Originals $s 'my guards' @('scripts\guards_spawner.script')
    Add-Originals $s 'compass' @('scripts\markers.script', 'scripts\markers_utils.script')
    # Demonized's Perk-Based Artefacts ships the same script name as Artefacts Reinvention (which is off)
    Add-Originals $s '52- Perk-Based Artefacts - Demonized' @('scripts\perk_based_artefacts.script') 'demonized'
    # Beef's NVG without FDDA Redone: its own script must stay (the patched one calls FDDA's lam2)
    Add-Originals $s "189- Beef's NVG - theRealBeef" @('scripts\z_beefs_nvgs.script') 'beef'
    Add-Originals $s '3D PDA' @('scripts\actor_effects.script')
    Add-Originals $s 'inertia' @('scripts\liz_inertia_expanded.script', 'scripts\liz_inertia_expanded_mcm.script')
    Add-Originals $s 'camera' @('scripts\camera_reanim_project.script') 'older'
    Add-Originals $s '190- Screen Space Shaders 24 - Ascii1457' @('shaders\r3\depth_of_field.ps')
    # the player's own install of the patch (FOMOD name) must not count, and is unticked as a conflict
    W "$r\GAMMA\mods\Bodycam GAMMA Patch\gamedata\scripts\perk_based_artefacts.script" 'their patch'
    Add-ModLine $s '+Bodycam GAMMA Patch'
    $pre = Snap $r
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $ml = ML $s; $m = "$r\GAMMA\mods"
    Check ($ml -contains "+$optPerf") "performance add-on ticked"
    foreach ($n in 'guards_spawner', 'markers', 'markers_utils') { Check ((T "$m\$optPerf\gamedata\scripts\$n.script") -eq "patched scripts\$n.script") "$n`: patched" }
    Check (-not (Test-Path -LiteralPath "$m\$optPerf\gamedata\scripts\perk_based_artefacts.script")) "another mod's perk_based_artefacts is left alone"
    Check (Test-Path -LiteralPath "$m\$optHand\gamedata\scripts\actor_effects.script") "3D PDA patched"
    Check (-not (Test-Path -LiteralPath "$m\$optHand\gamedata\scripts\z_beefs_nvgs.script")) "NVG script not patched without FDDA Redone"
    Check (-not (Test-Path -LiteralPath "$m\$optHand\gamedata\scripts\lam2.script")) "FDDA's script not added without FDDA Redone"
    Check ((T "$m\$optLand\gamedata\scripts\camera_reanim_project.script") -eq 'patched older scripts\camera_reanim_project.script') "older camera script gets its own copy"
    Check (-not (Test-Path -LiteralPath "$m\$optLand\versions")) "no versions folder left in the mod"
    Check ($ml -notcontains "+$optSprint") "sprint add-on not ticked without that mod"
    Check ($ml -notcontains "+$optSss" -and $script:lastOut -match 'only for Screen Space Shaders 23') "SSS 23 add-on not ticked on SSS 24"
    Check ([array]::IndexOf($ml, "+$optLand") -lt [array]::IndexOf($ml, '+camera')) "above the mods they patch"
    Check ($ml -contains '-Bodycam GAMMA Patch') "player's own patch install unticked"
    Check ($ml -notcontains "+$chairAddon") "chair fix not ticked without RE:DONE South"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $r "tree back to original after uninstall"
}

# GAMMA ships Anti-Lag itself since 2026-11: the add-on for the separate download must not be put over it
$scenarios['S90_gamma_own_antilag'] = {
    $s = New-Scenario 'S90_gamma_own_antilag'
    W "$($s.Root)\$mlRel" ((T "$($s.Root)\$mlRel").Replace('+Anti_Lag_for_GAMMA 1.2', "+Jack Harris's Anti Lag"))
    W "$($s.Root)\GAMMA\mods\Jack Harris's Anti Lag\gamedata\scripts\night_mutants.script" 'gamma anti lag'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -notcontains '+Add-on - Anti-Lag for GAMMA users') "add-on not ticked"
    Check ((ML $s) -contains "+Jack Harris's Anti Lag") "GAMMA's own stays ticked"
    Check ($script:lastOut -match "GAMMA's own Anti-Lag needs no patch") "says why"
}

$scenarios['S88_patch_addons_after_update'] = {
    $s = New-Scenario 'S88_patch_addons_after_update'
    Add-PatchZips $s
    $m = "$($s.Root)\GAMMA\mods"
    foreach ($k in $optFiles.Keys) { Add-Originals $s $(if ($k -eq $optSss) { '190- Screen Space Shaders 23 - Ascii1457' } else { "for $k" }) $optFiles[$k] }
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($k in $optFiles.Keys) {
        Check ((ML $s) -contains "+$k") "$k`: ticked"
        Check (@($optFiles[$k] | Where-Object { -not (Test-Path -LiteralPath "$m\$k\gamedata\$_") }).Count -eq 0) "$k`: all its files"
    }
    # GAMMA updates some scripts: the old copies must not win over the new ones, the others stay
    Add-Originals $s "for $optPerf" @('scripts\guards_spawner.script', 'scripts\markers.script') 'newer'
    Add-Originals $s "for $optSprint" $optFiles[$optSprint] 'newer'
    $c = Install $s
    Check ($c -eq 0) "after a GAMMA update exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -notcontains "+$optSprint") "sprint: unticked on another version"
    Check ($script:lastOut -match 'your guards_spawner.script, markers.script is another version, yours is kept') "says which are kept"
    Check ((ML $s) -contains "+$optPerf" -and (Test-Path -LiteralPath "$m\$optPerf\gamedata\scripts\perk_based_artefacts.script")) "the file that still fits stays"
    Check (-not (Test-Path -LiteralPath "$m\$optPerf\gamedata\scripts\guards_spawner.script")) "the outdated one is removed"
    Check (-not (Test-Path -LiteralPath "$m\$optPerf\gamedata\scripts\markers_utils.script")) "the compass scripts go together"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# v0.7.7 to v0.7.9 had one add-on per option: all 17 go, whatever is in them
$scenarios['S89_old_patch_addons_removed'] = {
    $s = New-Scenario 'S89_old_patch_addons_removed'
    Add-PatchZips $s
    $m = "$($s.Root)\GAMMA\mods"; $rel = 'gamedata\scripts\footstep_sounds.script'
    $ours = 'Add-on - Patch Doom Inspect'; $edited = 'Add-on - Patch Oleh MovementSFX'
    W "$m\$ours\$rel" 'shipped by an old pack'
    W "$m\$edited\$rel" 'edited by the player'
    Add-ModLine $s "+$ours"; Add-ModLine $s "+$edited"
    $names = @((Get-Content -LiteralPath "$PSScriptRoot\..\catalogue.json" -Raw -Encoding UTF8 | ConvertFrom-Json).modNames | Where-Object { $_ -like 'Add-on - Patch *' })
    Check ($names.Count -eq 17) "all 17 old names are known (got $($names.Count))"
    $p = "$($s.Pack)\catalogue.json"; $cat = Get-Content -LiteralPath $p -Raw -Encoding UTF8 | ConvertFrom-Json
    $cat.modNames = @($cat.modNames) + $names
    W $p ($cat | ConvertTo-Json -Depth 4)
    Add-CatalogueEntry $s (Sha "$m\$ours\$rel") 'old pack'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check (-not (Test-Path -LiteralPath "$m\$ours")) "our old add-on is removed"
    Check ((ML $s) -notcontains "+$ours") "and gone from the list"
    Check ((ML $s) -notcontains "+$edited") "an edited one is unticked"
    Check ((T "$m\$edited\$rel") -eq 'edited by the player') "but its files are kept"
}

$scenarios['S64_chair_fix_only_on_broken_redone'] = {
    $s = New-Scenario 'S64_chair_fix_only_on_broken_redone'
    Add-PatchZips $s
    $r = $s.Root
    $redone = 'xx-REDone Collection Vol.1 South v3.0 - eAkman'
    W "$r\GAMMA\mods\$redone\$chairRel" "local data = utils_stpk.get_physic_data(se_obj)`r`nutils_stpk.set_physic_data(data, se_obj)`r`n"
    Add-ModLine $s "+$redone"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$chairAddon") "chair fix ticked on RE:DONE South v3.0"
    $ml = ML $s
    Check ([array]::IndexOf($ml, "+$chairAddon") -lt [array]::IndexOf($ml, "+$redone")) "chair fix above RE:DONE South in priority"
    # a RE:DONE update that no longer rewrites the record: the add-on is dropped again
    W "$r\GAMMA\mods\$redone\$chairRel" "-- fixed upstream`r`n"
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -notcontains "+$chairAddon") "chair fix unticked once RE:DONE no longer has the broken script"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- 3DSS 5.02 helpers (v0.7.7) ----------------------------------------------------
# Pack mod 1 (patch 2.1.1) needs 3DSS 5.03+. On 5.02 (no z_3dss_shared.script) the helpers add-on is ticked.
$tdssHelp = 'Add-on - 3DSS 5.02 helpers'
$scenarios['S65_3dss502_helpers'] = {
    $s = New-Scenario 'S65_3dss502_helpers'
    New-Zip "$($s.Pack)\STEP 3 - Optional\$tdssHelp.zip" @{ 'gamedata\scripts\z_3dss_shared.script' = 'helpers' }
    $r = $s.Root
    $tdss = "$r\GAMMA\mods\410- 3DSS for GAMMA"
    W "$tdss\gamedata\scripts\z_3d_scopes.script" '-- 3dss 5.02'
    # the player's own patch install holds the helper; it must not count (it is unticked as a conflict)
    W "$r\GAMMA\mods\Bodycam GAMMA Patch\gamedata\scripts\z_3dss_shared.script" 'their copy'
    Add-ModLine $s '+Bodycam GAMMA Patch'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$tdssHelp") "3DSS 5.02: helpers ticked"
    # GAMMA update to 3DSS 5.03+: dropped again
    W "$tdss\gamedata\scripts\z_3dss_shared.script" '-- 3dss 5.05'
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -notcontains "+$tdssHelp") "3DSS 5.03+: helpers unticked"
    Check ($script:lastOut -match '3DSS 5.02 helpers \(your 3DSS is 5.03 or newer\)') "says why"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- Steam Audio cache off by default (v0.7.7) ----------------------------------------
# Its baked data makes the engine switch Steam Audio on by itself. Unticked once per install; a
# player's re-tick is kept on re-runs; the uninstaller ticks it back.
$steamCache = 'Xray Monolith Bodycam Steam Audio Cache'
$scenarios['S66_steam_audio_cache_off_once'] = {
    $s = New-Scenario 'S66_steam_audio_cache_off_once'
    $r = $s.Root
    W "$r\GAMMA\mods\$steamCache\gamedata\steam_audio\l01_escape.bin" 'baked'
    Add-ModLine $s "+$steamCache"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "-$steamCache") "cache mod unticked on install"
    Check ($script:lastOut -match 'Steam Audio is off by default') "summary says so"
    # the player ticks it again: a re-run keeps it
    W "$r\$mlRel" (((ML $s) -replace "^-$([regex]::Escape($steamCache))$", "+$steamCache") -join "`r`n") + "`r`n"
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$steamCache") "player's re-tick kept on re-run"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$steamCache") "ticked after uninstall"
}

# --- v0.7.7: the Atmospherics MO2 uses decides RC8.1+, not any ticked RC8.2 ------------------------
# RC8.2 ticked but RC8 Hotfix 4 above it: the RC8.1+ add-ons put RC8.2's HUD header and calls on HF4's
# shaders (player crashes 2026-12-11). The winning atmos_hud_mtl.h decides: RC8.1+'s defines ATMOS_HUD_MS_PBR.
$scenarios['S67_atmos_winner_decides_rc81'] = {
    $s = New-Scenario 'S67_atmos_winner_decides_rc81'
    $r = $s.Root
    $r82 = 'Atmospherics 2.69 RC8.2'; $hf4 = 'xx-290- Atmospherics v2.69 RC8 Hotfix 4 - Hippobot'
    $wd = 'xx-Wearable Devices v0.9.4 - Sulik, Jeremussy, & Wiarubane'; $sil = 'xx-Silencer Overheat v1.9.1 - 8BitCat'
    Add-AtmosAddonZip $s; Add-AtmosRc82AddonZip $s; Add-SilencerAddonZip $s; Add-WdAddonZip $s
    Add-SilencerMod $s $sil $silOld; Add-WdMod $s $wd
    Add-AtmosRc82Mod $s $r82
    W "$r\GAMMA\mods\$r82\gamedata\shaders\r3\atmos_hud_mtl.h" "#define ATMOS_HUD_MS_PBR 0.021505f"
    Add-AtmosMod $s $hf4                                  # added last = higher priority: HF4 wins
    W "$r\GAMMA\mods\$hf4\gamedata\shaders\r3\atmos_hud_mtl.h" "#define ATMOS_HUD_MS_ENCODED 0.064516f"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$atmosAddon") "HF4 wins: RC7/RC8 add-on ticked"
    Check ((ML $s) -notcontains "+$atmosRc82Addon") "HF4 wins: RC8.2 add-on not ticked"
    Check ((ML $s) -contains "+$silAddon") "HF4 wins: guarded Silencer add-on still ticked"
    Check ((ML $s) -notcontains "+$wdAddon") "HF4 wins: WD RC8.1+ add-on not ticked"
    # the player unticks HF4: RC8.2 wins, the RC8.1+ add-ons come in
    W "$r\$mlRel" (((ML $s) -replace "^\+$([regex]::Escape($hf4))$", "-$hf4") -join "`r`n") + "`r`n"
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$atmosRc82Addon" -and (ML $s) -notcontains "+$atmosAddon") "RC8.2 wins: RC8.2 add-on, not the RC7/RC8 one"
    Check ((ML $s) -contains "+$silAddon" -and (ML $s) -contains "+$wdAddon") "RC8.2 wins: Silencer and WD add-ons ticked"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
}

# --- v0.7.9: Glossy 3.x floating debris in PiP scopes (Trohm) ---------------------------------------
# The Glossy add-on also carries the player's own debris pixel shaders with O.color wrapped in
# scope_reference_particle() and the transfer header included, so the engine replays them into the scope.
$scenarios['S71_glossy_debris_pip'] = {
    $s = New-Scenario 'S71_glossy_debris_pip'
    Add-StockAddons $s
    New-Sss24Setup $s
    Add-Atmos $s $atmos83 'rc83'
    Add-GlossyMod $s 'Glossy Puddles Overhaul' -V27
    $g = "$($s.Root)\GAMMA\mods\Glossy Puddles Overhaul\gamedata\shaders\r3"
    W "$g\gp_debris_mat.ps" "#include `"gp_debris_mat.h`"`r`ngpd_mat_out main( v2p I )`r`n{`r`n`tgpd_mat_out O;`r`n`tO.color = gpd_mat_main(I);`r`n`treturn O;`r`n}`r`n"
    W "$g\gp_debris.h" "#include `"gp_debris_common.h`"`r`ngpd_leaf_out main( v2p I )`r`n{`r`n`tO.color = gpd_leaf_main(I);`r`n}`r`n"
    W "$g\gp_debris_common.h" "float gpd_common;`r`n"
    W "$g\gp_debris_odd.ps" "main()`r`n{`r`n`tO.color = gpd_a_main(I);`r`n`tO.color = gpd_b_main(I);`r`n}`r`n"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $a = "$($s.Root)\GAMMA\mods\Add-on - Glossy Puddles Overhaul users\gamedata\shaders\r3"
    $t = T "$a\gp_debris_mat.ps"
    Check ($t -match '^#include "scope_reference_particle_transfer\.h"') "debris mat shader includes the transfer header first"
    Check ($t -match "(?m)^\tfloat4 gp_pip_color = gpd_mat_main\(I\);\r\n\tgp_pip_color\.rgb = lerp\(gp_pip_color\.rgb, max\(gp_pip_color\.rgb, 0\), step\(0\.5, scope_reference_particle_transfer\.x\)\);\r\n\tO\.color = gp_pip_color;") "debris mat colour clamped in the scope, branchless, indent kept"
    Check ((T "$a\gp_debris.h") -match 'float4 gp_pip_color = gpd_leaf_main\(I\);') "leaf header patched"
    Check (-not (Test-Path -LiteralPath "$a\gp_debris_common.h")) "debris files without a colour line are not copied"
    Check (-not (Test-Path -LiteralPath "$a\gp_debris_odd.ps")) "two colour lines: left alone"
    Check ($script:lastOut -match "unknown debris shader layout in 'gp_debris_odd\.ps'") "and says so"
    Check (Test-Path -LiteralPath "$a\deffer_impl_flat.ps") "the DLSS shader is still built"
    Check ((T "$($s.Root)\GAMMA\mods\Add-on - Glossy Puddles Overhaul users\meta.ini") -match 'floating debris in PiP scopes') "meta.ini names the debris"
    # a re-run over an already patched copy does not patch twice
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $t = T "$a\gp_debris_mat.ps"
    Check (([regex]::Matches($t, 'scope_reference_particle_transfer\.h')).Count -eq 1 -and ([regex]::Matches($t, 'float4 gp_pip_color')).Count -eq 1) "re-run: patched once"
    Check ($script:lastOut -notmatch [string][char]0x2014) "no em dash in the output"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check (-not (Test-Path -LiteralPath "$a\gp_debris_mat.ps")) "uninstall removes the debris copies"
}

# --- v0.8.1: Trohm's shader add-on is gone (the engine does the blood), its 3DSS battery script stays; blood art ----
$xtrohm = '9 - xTrohm Blood Decals (optional)'
$scenarios['S80_old_trohm_addon_removed'] = {
    $s = New-Scenario 'S80_old_trohm_addon_removed'
    $old = 'Add-on - Trohm Blood and Shader Fixes'
    New-Zip "$($s.Pack)\STEP 2 - MO2 mods\$xtrohm.zip" @{ 'gamedata\shaders\r3\gpu_blood_wounds.h' = 'xtrohm header' }
    # what v0.8.0 left: the add-on, one file of it changed by the player
    $names = @((Get-Content -LiteralPath "$PSScriptRoot\..\catalogue.json" -Raw -Encoding UTF8 | ConvertFrom-Json).modNames)
    Check ($names -contains $old) "the real catalogue knows the old add-on"
    $p = "$($s.Pack)\catalogue.json"; $cat = Get-Content -LiteralPath $p -Raw -Encoding UTF8 | ConvertFrom-Json
    $cat.modNames = @($cat.modNames) + $old
    W $p ($cat | ConvertTo-Json -Depth 4)
    $a = "$($s.Root)\GAMMA\mods\$old\gamedata"
    W "$a\shaders\r3\pp_blur.ps" 'compat 0.71'                # in the test catalogue = proven ours
    W "$a\scripts\z_3dss_thermal_battery.script" 'changed by the player'
    W "$($s.Root)\GAMMA\mods\Trohm Slop Fixes\gamedata\shaders\r3\deffer_base_bump.ps" 'trohm test build'
    Add-ModLine $s "+$old"; Add-ModLine $s '+Trohm Slop Fixes'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check (-not (Test-Path -LiteralPath "$($s.Root)\GAMMA\mods\$old")) "the old add-on is removed"
    Check (-not ((ML $s) -match [regex]::Escape($old))) "its line in MO2 too"
    Check (@(Get-ChildItem -LiteralPath "$($s.Root)\.slopray\recovery" -Recurse -Filter z_3dss_thermal_battery.script).Count -eq 1) "the player's changed file is in the recovery folder"
    Check ((ML $s) -contains '-Trohm Slop Fixes') "Trohm's own test build is unticked"
    Check ((ML $s) -contains "+$xtrohm") "xTrohm Blood Decals installed ticked"
    W "$($s.Root)\$mlRel" (((ML $s) -replace [regex]::Escape("+$xtrohm"), "-$xtrohm") -join "`r`n")
    $c = Install $s
    Check ($c -eq 0) "re-run exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "-$xtrohm") "re-run keeps xTrohm unticked when the player unticked it"
    # what a v0.8.0 install left behind: unticked, and no note in the record
    $rj = "$($s.Root)\.slopray\record.json"
    $rec = Get-Content -LiteralPath $rj -Raw -Encoding UTF8 | ConvertFrom-Json
    Check ($rec.bloodDecalsOn -eq $true) "the record remembers the tick"
    $rec.PSObject.Properties.Remove('bloodDecalsOn')
    W $rj ($rec | ConvertTo-Json -Depth 8)
    $c = Install $s
    Check ($c -eq 0) "update from v0.8.0 exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((ML $s) -contains "+$xtrohm") "update from v0.8.0 ticks xTrohm once"
    W "$($s.Root)\$mlRel" (((ML $s) -replace [regex]::Escape("+$xtrohm"), "-$xtrohm") -join "`r`n")
    $c = Install $s
    Check ((ML $s) -contains "-$xtrohm") "unticked again by the player after that: stays unticked"
}
$scenarios['S81_thermal_battery_fix'] = {
    $z = 'Add-on - Thermal Battery Fix'; $g = 'gamedata\scripts\z_3dss_thermal_battery.script'
    foreach ($case in 'fits', 'other version', 'no 3DSS battery') {
        $s = New-Scenario "S81_battery_$($case -replace ' ', '_')"
        New-Zip "$($s.Pack)\STEP 3 - Optional\$z.zip" @{ $g = 'fixed battery' }
        # the test pack's "original" of the script is this text
        $f = "$($s.Pack)\install.ps1"
        $sha = [Security.Cryptography.SHA256]::Create()
        $hash = -join ($sha.ComputeHash([Text.Encoding]::ASCII.GetBytes("battery original`n")) | ForEach-Object { $_.ToString('x2') })
        W $f ((T $f) -replace "('scripts\\z_3dss_thermal_battery\.script' = )'[0-9a-f]{64}'", "`$1'$hash'")
        if ($case -ne 'no 3DSS battery') { W "$($s.Root)\GAMMA\mods\410- 3DSS for GAMMA\$g" $(if ($case -eq 'fits') { "battery original`r`n" } else { 'a newer 3DSS' }) }
        $c = Install $s
        Check ($c -eq 0) "$case`: exit 0 (got $c)"; Show-OnFail ($c -eq 0)
        if ($case -ne 'fits') { Check (-not (Test-Path -LiteralPath "$($s.Root)\GAMMA\mods\$z") -and -not ((ML $s) -match $z)) "$case`: not installed"; continue }
        Check ((T "$($s.Root)\GAMMA\mods\$z\$g") -eq 'fixed battery') "$case`: installed"
        Check ([Array]::IndexOf((ML $s), "+$z") -ge 0 -and [Array]::IndexOf((ML $s), "+$z") -lt [Array]::IndexOf((ML $s), '+410- 3DSS for GAMMA')) "$case`: ticked, above 3DSS"
        # 3DSS is updated afterwards: the old copy must not stay on over it
        W "$($s.Root)\GAMMA\mods\410- 3DSS for GAMMA\$g" 'a newer 3DSS'
        $c = Install $s
        Check ($c -eq 0 -and (ML $s) -contains "-$z") "after a 3DSS update: unticked (got $c)"
        $c = Uninstall $s
        Check (-not (Test-Path -LiteralPath "$($s.Root)\GAMMA\mods\$z\$g")) "uninstall removes it (got $c)"
    }
}
$scenarios['S82_near_blur_once'] = {
    foreach ($case in @(@('0.', '0.02', 'the 0 an older pack wrote becomes 0.02'), @('1.', '0.02', 'the old engine default 1 becomes 0.02'), @('0.5', '0.5', 'a value the player set stays'))) {
        $s = New-Scenario "S82_near_blur_$($case[0])x"
        $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
        # what a v0.7.9 install left behind
        $f = "$($s.Pack)\install.ps1"; $now = T $f
        W $f ($now -replace "('r__svp_near_blur'\s*=\s*)'0\.02'", "`$1'0.'")
        $c = Install $s
        Check ($c -eq 0) "old install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
        Check ((T $ltx) -match '(?m)^r__svp_near_blur 0\.\s*$') "old pack wrote 0"
        W $f $now
        W $ltx ((T $ltx) -replace '(?m)^r__svp_near_blur 0\.', "r__svp_near_blur $($case[0])")
        $c = Install $s
        Check ($c -eq 0) "update exit 0 (got $c)"; Show-OnFail ($c -eq 0)
        Check ((T $ltx) -match "(?m)^r__svp_near_blur $([regex]::Escape($case[1]))\s*`$") $case[2]
        W $ltx ((T $ltx) -replace '(?m)^r__svp_near_blur \S+', 'r__svp_near_blur 0')
        $c = Install $s
        if ($case[0] -ne '0.5') { Check ((T $ltx) -match '(?m)^r__svp_near_blur 0\s*$') "switched off again by the player after that: stays off" }
    }
}

# v0.8.1: the PiP laser look. v0.8.0's saved defaults are replaced once, the player's own values stay
$scenarios['S96_laser_defaults_once'] = {
    $s = New-Scenario 'S96_laser_defaults_once'
    $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
    W $ltx ((T $ltx).TrimEnd() + "`r`nr__svp_laser_blur_boost 1.5`r`nr__svp_laser_blur_falloff 1.6`r`nr__svp_laser_blur_inner 0.15`r`nr__svp_laser_blur_strength 25.`r`nr__svp_laser_flicker_strength 1.`r`n")
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($l in 'blur_boost 0.5', 'blur_falloff 0.5', 'blur_inner 0.', 'flicker_strength 1.05') {
        Check ((T $ltx) -match "(?m)^r__svp_laser_$([regex]::Escape($l))\s*`$") "old default replaced: $l"
    }
    Check ((T $ltx) -match '(?m)^r__svp_laser_blur_strength 25\.\s*$') "a value the player set stays"
    Check ((T $ltx) -notmatch 'laser_dust_strength') "a missing setting is left to the engine"
    W $ltx ((T $ltx) -replace '(?m)^r__svp_laser_blur_boost \S+', 'r__svp_laser_blur_boost 1.5')
    $c = Install $s
    Check ($c -eq 0 -and (T $ltx) -match '(?m)^r__svp_laser_blur_boost 1\.5\s*$') "set back by the player after that: stays (got $c)"
    W $ltx ((T $ltx) -replace '(?m)^r__svp_laser_blur_boost \S+', 'r__svp_laser_blur_boost 0.5')
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "uninstall puts the old values back"
}

# v0.8.2: its first pack switched the sharp scope lens on for everybody; the next one puts the old scope settings back once
$scenarios['S100_scope_settings_back_once'] = {
    $first = [ordered]@{ 'r__svp_lens_after_upscale' = '2'; 'r__svp_lod' = '1.'; 'r__svp_cull_ssa' = '4.'; 'r__svp_skip_ssr' = '1' }
    $s = New-Scenario 'S100_scope_settings_back_once'
    $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
    $f = "$($s.Pack)\install.ps1"; $now = T $f; $old = $now
    foreach ($k in $first.Keys) { $old = $old -replace "(?m)^(\s*'$k'\s*=\s*)'[^']*'", "`$1'$($first[$k])'" }
    $pre = Snap $s.Root
    W $f $old
    $c = Install $s
    Check ($c -eq 0) "first v0.8.2 install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($k in $first.Keys) { Check ((T $ltx) -match "(?m)^$k $([regex]::Escape($first[$k]))\s*`$") "first pack wrote $k $($first[$k])" }
    # the player picked their own culling strength
    W $ltx ((T $ltx) -replace '(?m)^r__svp_cull_ssa 4\.', 'r__svp_cull_ssa 2.')
    # and the costly lens mode, which that pack's menu went on showing as Off
    W $ltx ((T $ltx) -replace '(?m)^r__svp_lens_after_upscale 2', 'r__svp_lens_after_upscale 1')
    W $f $now
    $c = Install $s
    Check ($c -eq 0) "update exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($k in 'r__svp_lens_after_upscale', 'r__svp_lod', 'r__svp_skip_ssr') { Check ((T $ltx) -match "(?m)^$k 0(\.0*)?\s*`$") "put back: $k 0" }
    Check ((T $ltx) -match '(?m)^r__svp_cull_ssa 2\.\s*$') "a value the player set stays"
    W $ltx ((T $ltx) -replace '(?m)^r__svp_lod \S+', 'r__svp_lod 1.' -replace '(?m)^r__svp_lens_after_upscale \S+', 'r__svp_lens_after_upscale 1')
    $c = Install $s
    Check ($c -eq 0 -and (T $ltx) -match '(?m)^r__svp_lod 1\.\s*$' -and (T $ltx) -match '(?m)^r__svp_lens_after_upscale 1\s*$') "chosen by the player after that: stays (got $c)"
    W $ltx ((T $ltx) -replace '(?m)^r__svp_lens_after_upscale \S+', 'r__svp_lens_after_upscale 0')
    W $ltx ((T $ltx) -replace '(?m)^r__svp_lod \S+', 'r__svp_lod 0.' -replace '(?m)^r__svp_cull_ssa \S+', 'r__svp_cull_ssa 4.')
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "uninstall puts the old values back"
}

$scenarios['S101_lamp_glow_default_once'] = {
    $s = New-Scenario 'S101_lamp_glow_default_once'
    $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
    W $ltx ((T $ltx).TrimEnd() + "`r`nr_rt_fog_lamps 0.35`r`n")
    $pre = Snap $s.Root
    $c = Install $s
    Check ($c -eq 0 -and (T $ltx) -match '(?m)^r_rt_fog_lamps 0\.15\s*$') "old default 0.35 becomes 0.15 (got $c)"; Show-OnFail ($c -eq 0)
    W $ltx ((T $ltx) -replace '(?m)^r_rt_fog_lamps \S+', 'r_rt_fog_lamps 0.35')
    $c = Install $s
    Check ($c -eq 0 -and (T $ltx) -match '(?m)^r_rt_fog_lamps 0\.35\s*$') "chosen by the player after that: stays (got $c)"
    W $ltx ((T $ltx) -replace '(?m)^r_rt_fog_lamps \S+', 'r_rt_fog_lamps 0.15')
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "uninstall puts the old glow back"
    $s = New-Scenario 'S101_lamp_glow_other_value'
    $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
    W $ltx ((T $ltx).TrimEnd() + "`r`nr_rt_fog_lamps 0.5`r`n")
    $c = Install $s
    Check ($c -eq 0 -and (T $ltx) -match '(?m)^r_rt_fog_lamps 0\.5\s*$') "another value stays (got $c)"
}

# --- v0.8.0: renamed copies of the engine archive that the game still loads (player reports 2026-12-22) ----------
$dbDir = 'Anomaly\db\mods'
$scenarios['S83_stray_archives'] = {
    $s = New-Scenario 'S83_stray_archives'
    $r = $s.Root; $d = "$r\$dbDir"
    W "$d\00_modded_exes_gamedata.old.db0" 'SR db0 of some hand install'
    W "$d\00_modded_exes_gamedata - Copy.db0" 'another copy'
    W "$d\zz_mine.db0" 'SR db0 v0.5.2'                      # renamed, but its content is one of our archives
    W "$d\000_shader_placeholder.db0" 'placeholder'
    W "$d\00_modded_exes_gamedata.db0.bak" 'not loaded by the game'
    W "$d\my_own_mod.db0" 'a mod of the player'
    W "$r\GAMMA\overwrite\db\mods\00_modded_exes_gamedata.db0" 'copy in overwrite'
    W "$r\GAMMA\mods\Old exes renamed\db\mods\00_modded_exes_gamedata.old.db0" 'old exes db'
    Add-ModLine $s '+Old exes renamed'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $names = @(Get-ChildItem -LiteralPath $d -File | ForEach-Object Name | Sort-Object) -join '|'
    Check ($names -eq '00_modded_exes_gamedata.db0|00_modded_exes_gamedata.db0.bak|000_shader_placeholder.db0|my_own_mod.db0' -or
           $names -eq '000_shader_placeholder.db0|00_modded_exes_gamedata.db0|00_modded_exes_gamedata.db0.bak|my_own_mod.db0') "only the old copies left the folder ($names)"
    Check ((T "$d\00_modded_exes_gamedata.db0") -eq 'SR db0 v0.5.2') "the new archive is in place"
    Check (-not (Test-Path -LiteralPath "$r\GAMMA\overwrite\db\mods\00_modded_exes_gamedata.db0")) "copy in MO2's overwrite moved too"
    $rec = @(Get-ChildItem -LiteralPath "$r\.slopray\recovery" -Recurse -File | ForEach-Object Name)
    Check (@($rec | Where-Object { $_ -like '*.db0' }).Count -eq 4) "all four are in the recovery folder, none deleted"
    Check ((ML $s) -contains '-Old exes renamed') "a mod with a renamed archive is unticked"
    Check ($script:lastOut -match "'my_own_mod\.db0' is not from this pack") "warns about an unknown archive"
    Check ($script:lastOut -notmatch "'(000_shader_placeholder|00_modded_exes_gamedata[^']*)' is not from this pack") "and not about the engine's own, the placeholder or the moved copies"
    Check ((T "$r\.slopray\backup\$dbDir\00_modded_exes_gamedata.db0") -eq 'GAMMA original db0') "the player's own archive is the backup"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$d\00_modded_exes_gamedata.db0") -eq 'GAMMA original db0') "uninstall puts the player's archive back"
    Check (-not (Test-Path -LiteralPath "$d\00_modded_exes_gamedata.old.db0")) "uninstall does not bring the old copy back"
}
$scenarios['S84_stray_archive_uninstall'] = {
    $s = New-Scenario 'S84_stray_archive_uninstall'
    $r = $s.Root; $d = "$r\$dbDir"
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    W "$d\00_modded_exes_gamedata.old.db0" 'made by hand after the install'
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check (-not (Test-Path -LiteralPath "$d\00_modded_exes_gamedata.old.db0")) "uninstaller moves the old copy"
    Check ($script:lastOut -match 'old copy of the engine archive that the game still loaded') "and says where it went"
    # a copy that turns up after the uninstall: a second run still handles it
    W "$d\00_modded_exes_gamedata (1).db0" 'again'
    $c = Uninstall $s
    Check ($c -eq 0 -and -not (Test-Path -LiteralPath "$d\00_modded_exes_gamedata (1).db0")) "a second uninstall run moves a later copy (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$d\00_modded_exes_gamedata.db0") -eq 'GAMMA original db0') "the player's archive stays"
}
$scenarios['S85_old_db0_is_the_original'] = {
    # installed an older pack by hand: ours in place, their own renamed to .old.db0
    $s = New-Scenario 'S85_old_db0_is_the_original'
    $r = $s.Root; $d = "$r\$dbDir"
    W "$d\00_modded_exes_gamedata.old.db0" (T "$d\00_modded_exes_gamedata.db0")
    W "$d\00_modded_exes_gamedata.db0" 'SR db0 v0.5.2'
    W "$($s.Pack)\STEP 1 - Engine\db\mods\00_modded_exes_gamedata.db0" 'SR db0 v0.8.0'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$d\00_modded_exes_gamedata.db0") -eq 'SR db0 v0.8.0') "new archive in place"
    Check (@(Get-ChildItem -LiteralPath $d -Filter '*.db0').Count -eq 1) "no second archive"
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T "$d\00_modded_exes_gamedata.db0") -eq 'GAMMA original db0') "uninstall restores the original from .old.db0"
}
$scenarios['S86_reload_fix'] = {
    $s = New-Scenario 'S86_reload_fix'
    $z = 'Add-on - Reload Animation Fix'; $g = 'gamedata\scripts'
    New-Zip "$($s.Pack)\STEP 3 - Optional\$z.zip" @{ "$g\oleh_fluid_weapon_draw_reload.script" = 'fixed oleh'; "$g\ver_dynamic_reload_speeds.script" = 'fixed drs' }
    # the test pack's "original" of Oleh's script is this text
    $f = "$($s.Pack)\install.ps1"; $orig = "oleh original`r`n"
    $sha = [Security.Cryptography.SHA256]::Create()
    $hash = -join ($sha.ComputeHash([Text.Encoding]::ASCII.GetBytes("oleh original`n")) | ForEach-Object { $_.ToString('x2') })
    W $f ((T $f) -replace "('scripts\\oleh_fluid_weapon_draw_reload\.script' = )'[0-9a-f]{64}'", "`$1'$hash'")
    W "$($s.Root)\GAMMA\mods\Oleh\$g\oleh_fluid_weapon_draw_reload.script" $orig
    W "$($s.Root)\GAMMA\mods\DRS\$g\ver_dynamic_reload_speeds.script" 'some other version'
    Add-ModLine $s '+Oleh'; Add-ModLine $s '+DRS'
    $c = Install $s
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    $a = "$($s.Root)\GAMMA\mods\$z\$g"
    Check ((T "$a\oleh_fluid_weapon_draw_reload.script") -eq 'fixed oleh') "script whose original is in use: fixed"
    Check (-not (Test-Path -LiteralPath "$a\ver_dynamic_reload_speeds.script")) "another version: left alone"
    Check ([Array]::IndexOf((ML $s), "+$z") -ge 0 -and [Array]::IndexOf((ML $s), "+$z") -lt [Array]::IndexOf((ML $s), '+Oleh')) "ticked, above the mod it fixes"
}

# --- no performance regressions (Walter's rule, docs/DISTRIBUTION.md): a setting that costs FPS ships off ----------
$scenarios['S87_no_fps_regression'] = {
    $script:scenario = 'S87_no_fps_regression'
    Write-Host "  $($script:scenario)"
    $repo = Split-Path -Parent $src
    # engine defaults: raising one of these needs a benchmark and Walter's OK first
    $cpp = (T "$repo\src\Layers\xrRender\svp_console.cpp") + (T "$repo\src\Layers\xrRender\xrRender_console.cpp")
    foreach ($d in @(@('ps_r__svp_lens_after_upscale', 0), @('ps_r_upscaler_post_after', 0), @('ps_r__svp_supersample', 1.2),
                     @('ps_r__svp_lens_shooter', 0), @('ps_r__svp_sss_sun', 0), @('ps_r__svp_wpn_dof', 0))) {
        $m = [regex]::Match($cpp, "(?m)^(?:int|float|u32) $($d[0]) = ([0-9.]+)f?;")
        Check ($m.Success -and [double]::Parse($m.Groups[1].Value, [Globalization.CultureInfo]::InvariantCulture) -le $d[1]) "engine default $($d[0]) is at most $($d[1]) (found '$($m.Groups[1].Value)')"
    }
    Check ($cpp -match '(?m)^int ps_r__svp_skip_volumetric = 1;') "engine default: no volumetric lights in the scope pass"
    # the installer and both copies of the menu agree
    Check ((T "$src\install.ps1") -match "(?m)^\s*'r__svp_lens_after_upscale'\s*=\s*'0'") "installer writes r__svp_lens_after_upscale 0"
    foreach ($g in 'gamedata', 'extras\dlss_gamma\gamedata') {
        Check ((T "$repo\$g\scripts\modxml_dlss_options.script") -match 'id = "svp_lens_after_upscale", type = "list", val = 0,') "menu default is Off ($g)"
    }
    # v0.7.8 shipped with it on and its installer did not touch it: the update turns the saved 1 off, once
    $s = New-Scenario 'S87_no_fps_regression'
    $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
    $f = "$($s.Pack)\install.ps1"; $now = T $f
    W $f ($now -replace "(?m)^\s*'r__svp_lens_after_upscale'.*\r?\n", '')
    $c = Install $s
    Check ($c -eq 0) "old install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    W $ltx ((T $ltx).TrimEnd() + "`r`nr__svp_lens_after_upscale 1`r`n")
    W $f $now
    $c = Install $s
    Check ($c -eq 0) "update exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Check ((T $ltx) -match '(?m)^r__svp_lens_after_upscale 0\s*$' -and (T $ltx) -notmatch '(?m)^r__svp_lens_after_upscale 1') "the 1 saved by v0.7.8 becomes 0"
    W $ltx ((T $ltx) -replace '(?m)^r__svp_lens_after_upscale 0', 'r__svp_lens_after_upscale 1')
    $c = Install $s
    Check ((T $ltx) -match '(?m)^r__svp_lens_after_upscale 1\s*$') "switched on by the player after that: stays on"
}

# DLSS 5 for AMD: unpacked and built before anything changes; a failed build or a wrong model falls back to the FSR install
$scenarios['S92_amd_dlss5'] = {
    $exe = "$base\python.exe"
    [void][IO.Directory]::CreateDirectory($base)
    # stand-in for the bundled Python: the two steps that matter here are reading the DLL and writing the model
    Add-Type -OutputType ConsoleApplication -OutputAssembly $exe -TypeDefinition 'using System; using System.IO; class P { static string V(string[] a, string k) { return a[Array.IndexOf(a, k) + 1]; } static int Main(string[] a) { int i = Array.FindIndex(a, x => x.EndsWith(".py")); if (i < 0 || !File.Exists(a[i])) return 2; if (File.Exists(AppDomain.CurrentDomain.BaseDirectory + "fail.txt")) { Console.Error.WriteLine("Traceback"); Console.Error.WriteLine("OSError: disk is full"); return 1; } string n = Path.GetFileName(a[i]); if (n == "inspect_nr.py") File.WriteAllText(Path.Combine(Path.GetDirectoryName(V(a, "--output")), "dll.txt"), File.ReadAllText(a[i + 1])); if (n == "pack_model.py") { string o = V(a, "--out"); File.WriteAllText(o, "model of " + File.ReadAllText(Path.Combine(V(a, "--root"), "dll.txt")) + Path.GetFileName(o)); } return 0; } }'
    foreach ($case in 'good', 'wrong', 'crash') {
        $s = New-Scenario "S92_amd_dlss5_$case"
        $s8 = "$($s.Pack)\STEP 8 - AMD DLSS 5"; $bin = "$($s.Root)\Anomaly\bin"; $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
        W "$s8\m\MochizukiNrRuntime.dll" 'mochi'; W "$s8\m\dlssnr-amd\shaders\a.spv" 'spv'
        [IO.Compression.ZipFile]::CreateFromDirectory("$s8\m", "$s8\AMDNR-Mochi-1.zip"); Remove-Item -LiteralPath "$s8\m" -Recurse -Force
        [void][IO.Directory]::CreateDirectory("$s8\py"); Copy-Item -LiteralPath $exe "$s8\py\python.exe"
        if ($case -eq 'crash') { W "$s8\py\fail.txt" 'fail' }
        [IO.Compression.ZipFile]::CreateFromDirectory("$s8\py", "$s8\python-1-embed-amd64.zip"); Remove-Item -LiteralPath "$s8\py" -Recurse -Force
        foreach ($f in 'inspect_nr.py', 'unpack_swin_family.py', 'unpack_splitswin.py', 'unpack_vit.py', 'unpack_preblock.py', 'unpack_postblock.py', 'pack_model.py', 'descriptor.json', 'descriptor-small.json') { W "$s8\linux-model-tools\$f" 'x' }
        $sum = foreach ($f in 'dlssnr.bin', 'dlssnr-small.bin') { W "$base\h" "model of $(if ($case -eq 'wrong') { 'other' } else { 'dlss 5 model' })$f"; "$(Sha "$base\h")  $f" }
        W "$s8\model.sha256" ($sum -join "`n")
        $pre = Snap $s.Root
        $oldTemp = $env:TEMP; $env:TEMP = "$base\temp $case"; [void][IO.Directory]::CreateDirectory($env:TEMP)   # its own: tests run side by side; the space is on purpose
        try { $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'AMD Radeon RX 9070 XT', '-Amd', '-AmdDlss5') } finally { $left = @(Get-ChildItem -LiteralPath $env:TEMP -Directory -Filter 'slopray_amd_*'); $env:TEMP = $oldTemp }
        Check ($c -eq 0) "$case exit 0 (got $c)"; Show-OnFail ($c -eq 0)
        if ($case -ne 'good') {
            $why = $(if ($case -eq 'wrong') { 'was not built correctly' } else { 'inspect_nr\.py \(exit code 1\): OSError: disk is full' })
            Check ($script:lastOut -match $why -and $script:lastOut -match 'FSR is installed as normal') "$case model: says why and that FSR is installed"
            Check (-not (Test-Path -LiteralPath "$bin\MochizukiNrRuntime.dll") -and -not (Test-Path -LiteralPath "$bin\dlssnr-amd")) "$case model: nothing of AMD DLSS 5 installed"
            Check ((Test-Path -LiteralPath "$bin\AnomalyDX12.exe") -and (T $ltx) -match '(?m)^r_upscaler fsr3' -and (T $ltx) -notmatch 'r_nnr_enable') "$case model: the engine is installed with plain FSR, playable"
        } else {
            Check ((T "$bin\MochizukiNrRuntime.dll") -eq 'mochi' -and -not (Test-Path -LiteralPath "$bin\dxgi.dll") -and -not (Test-Path -LiteralPath "$bin\OptiScaler.ini")) "Mochi in Anomaly\bin, no OptiScaler"
            Check ((T "$bin\dlssnr-amd\dlssnr.bin") -eq 'model of dlss 5 modeldlssnr.bin' -and (T "$bin\dlssnr-amd\dlssnr-small.bin") -eq 'model of dlss 5 modeldlssnr-small.bin' -and (Test-Path -LiteralPath "$bin\dlssnr-amd\shaders\a.spv")) "both models built from the pack's NVIDIA file"
            Check (-not (Test-Path -LiteralPath "$bin\python.exe") -and -not (Test-Path -LiteralPath "$bin\inspect_nr.py")) "only what the game needs is copied"
            Check ((T $ltx) -match '(?m)^r_upscaler fsr4' -and (T $ltx) -notmatch 'r_nnr_enable') "FSR 4 set, neural rendering left off"
        }
        Check (-not (Test-Path -LiteralPath "$s8\linux-model-tools\__pycache__") -and $left.Count -eq 0) "$case the pack is not written to and the temp folder is removed"
        $c = Uninstall $s
        Assert-BackToOriginal $pre $s.Root "uninstall removes it all"
    }
}

# Neural Rendering (DLSS 5 for AMD) is off after every install, also where an earlier pack had written r_nnr_enable 1
$scenarios['S92_amd_dlss5_off'] = {
    $s = New-Scenario 'S92_amd_dlss5_off'
    $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"; $amd = @('-GpuName', 'AMD Radeon RX 6900 XT', '-Amd')
    $c = Run "$($s.Pack)\install.ps1" $s.Root $amd
    Check ($c -eq 0 -and (T $ltx) -notmatch 'r_nnr_enable') "fresh install: nothing written, the engine's own default is off (got $c)"
    foreach ($gpu in $amd, @('-GpuName', 'AMD Radeon RX 6900 XT')) {
        W $ltx ((T $ltx) -replace '(?m)^r_nnr_enable.*\r?\n', '').TrimEnd()
        W $ltx ((T $ltx) + "`r`nr_nnr_enable 1`r`nr_nnr_style 2`r`n")
        $c = Run "$($s.Pack)\install.ps1" $s.Root $gpu
        Check ($c -eq 0) "update exit 0 (got $c)"; Show-OnFail ($c -eq 0)
        Check ((T $ltx) -match '(?m)^r_nnr_enable 0\s*$' -and (T $ltx) -notmatch '(?m)^r_nnr_enable 1') "left on by an earlier pack: switched off"
        Check ((T $ltx) -match '(?m)^r_nnr_style 2\s*$') "its other settings stay"
    }
    $s = New-Scenario 'S92_amd_dlss5_off_back'
    $ltx = "$($s.Root)\Anomaly\appdata\user.ltx"
    W $ltx ((T $ltx).TrimEnd() + "`r`nr_nnr_enable 1`r`n")
    $pre = Snap $s.Root
    $c = Run "$($s.Pack)\install.ps1" $s.Root $amd
    Check ($c -eq 0 -and (T $ltx) -match '(?m)^r_nnr_enable 0\s*$') "first install by this installer: off (got $c)"
    $c = Uninstall $s
    Assert-BackToOriginal $pre $s.Root "uninstall puts the old line back"
}

# FSR frame gen 3x to 6x: RX 9000 gets NoExcuse-FG over AMD's DLL, every other card keeps AMD's
$scenarios['S95_amd_fsr_mfg'] = {
    $dll = 'amd_fidelityfx_framegeneration_dx12.dll'
    $n = 0
    foreach ($t in @('AMD Radeon RX 9070 XT / AMD Radeon(TM) Graphics', $true, $true), @('AMD Radeon RX 7900 XTX', $true, $false),
                   @('AMD Radeon RX 6800', $true, $false), @('NVIDIA GeForce RTX 5080', $false, $false),
                   @('NVIDIA GeForce RTX 4090 / AMD Radeon RX 9070', $true, $false), @('AMD Radeon RX 9070 XT', $false, $false)) {
        $gpuName, $amdBat, $want = $t; $n++
        $s = New-Scenario "S95_amd_fsr_mfg_$n"
        $s7 = "$($s.Pack)\STEP 7 - Frame generation"; $bin = "$($s.Root)\Anomaly\bin"
        W "$s7\bin\$dll" 'stock fg'
        W "$s7\AMD RX 9000 only - FSR frame gen 3x to 6x\bin\$dll" 'noexcuse fg'
        W "$s7\AMD RX 9000 only - FSR frame gen 3x to 6x\bin\fsr402_core.dll" 'stock fg'
        W "$s7\AMD RX 9000 only - FSR frame gen 3x to 6x\READ ME.txt" 'readme'
        $pre = Snap $s.Root
        $opt = @('-GpuName', $gpuName) + $(if ($amdBat) { '-Amd' })
        $c = Run "$($s.Pack)\install.ps1" $s.Root $opt
        Check ($c -eq 0) "$gpuName$(if ($amdBat) { ' -Amd' }): exit 0 (got $c)"; Show-OnFail ($c -eq 0)
        Check ((T "$bin\$dll") -eq $(if ($want) { 'noexcuse fg' } else { 'stock fg' }) -and (Test-Path -LiteralPath "$bin\fsr402_core.dll") -eq $want) "$gpuName$(if ($amdBat) { ' -Amd' }): $(if ($want) { 'NoExcuse-FG and its core' } else { "AMD's own DLL" })"
        Check (-not (Test-Path -LiteralPath "$bin\READ ME.txt")) "its readme stays in the pack"
        if ($want) {
            $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'NVIDIA GeForce RTX 5080')
            Check ($c -eq 0 -and (T "$bin\$dll") -eq 'stock fg') "card changed to NVIDIA: AMD's own DLL again (got $c)"; Show-OnFail ($c -eq 0)
        }
        $c = Uninstall $s
        Assert-BackToOriginal $pre $s.Root "uninstall removes it all"
    }
}

# v0.8.0's DLSS 5 for AMD was OptiScaler as dxgi.dll: an update takes it out, an RTX player's OptiScaler stays
$scenarios['S94_amd_optiscaler_retired'] = {
    $amd = @('-GpuName', 'AMD Radeon RX 9070 XT', '-Amd')
    foreach ($own in $false, $true) {
        $s = New-Scenario "S94_amd_optiscaler_retired_$own"
        $bin = "$($s.Root)\Anomaly\bin"; $f = "$($s.Pack)\install.ps1"; $now = T $f
        if ($own) { W "$bin\AMDNRFinalImageFlow.dll" 'the players own' }
        $pre = Snap $s.Root
        # stand-in for the v0.8.0 installer: the same record, those files in the plan
        $old8 = "$($s.Pack)\old amd"
        W "$old8\dxgi.dll" 'amdnr'; W "$old8\AMDNRFinalImageFlow.dll" 'flow'; W "$old8\OptiScaler.ini" 'amd ini'; W "$old8\OptiScaler\libxess.dll" 'amd xess'
        W $f ($now -replace '(?m)^\$oldAmd = @\(\)', "`$oldAmd = @(); Add-Set 'old' '$old8' 'Anomaly\bin'")
        $c = Run $f $s.Root $amd
        Check ($c -eq 0 -and (T "$bin\dxgi.dll") -eq 'amdnr' -and (T "$bin\OptiScaler\libxess.dll") -eq 'amd xess') "v0.8.0 stand-in in place (got $c)"; Show-OnFail ($c -eq 0)
        W "$bin\OptiScaler.ini" 'changed in its menu'
        W $f $now
        $before = Snap $s.Root
        $env:SLOPRAY_TEST_FAIL_AFTER = '3'
        try { $c = Run $f $s.Root $amd } finally { $env:SLOPRAY_TEST_FAIL_AFTER = $null }
        Check ($c -ne 0) "stopped half way (got $c)"
        Assert-BackToOriginal $before $s.Root "a failed update puts them back"
        $c = Run $f $s.Root $amd
        Check ($c -eq 0 -and $script:lastOut -match 'old AMD DLSS 5 files removed') "update exit 0 and says so (got $c)"; Show-OnFail ($c -eq 0)
        Check (-not (Test-Path -LiteralPath "$bin\dxgi.dll") -and -not (Test-Path -LiteralPath "$bin\AMDNRFinalImageFlow.dll") -and -not (Test-Path -LiteralPath "$bin\OptiScaler.ini") -and -not (Test-Path -LiteralPath "$bin\OptiScaler")) "OptiScaler and its folder are gone"
        Check (@(Get-ChildItem -LiteralPath "$($s.Root)\.slopray\recovery" -Recurse -File -Filter 'OptiScaler.ini').Count -eq 1) "the changed OptiScaler.ini is kept in recovery"
        $c = Run $f $s.Root $amd
        Check ($c -eq 0 -and $script:lastOut -notmatch 'old AMD DLSS 5') "a second run has nothing left to do (got $c)"
        $c = Uninstall $s
        Assert-BackToOriginal $pre $s.Root "uninstall is back to the original"
    }
    $s = New-Scenario 'S94_amd_optiscaler_retired_rtx'
    foreach ($i in 1, 2) { $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'NVIDIA GeForce RTX 3060') }
    Check ($c -eq 0 -and (Test-Path -LiteralPath "$($s.Root)\Anomaly\bin\dxgi.dll")) "RTX 30: OptiScaler stays (got $c)"
}

# v0.8.1: the uninstaller clears OptiScaler leftovers out of bin (player report 2026-12-24)
function New-OptiDll ($path) {
    # only the version info is read: a compiled stub named OptiScaler.dll carries it
    if (-not (Test-Path -LiteralPath "$base\OptiScaler.dll")) {
        [void][IO.Directory]::CreateDirectory($base)
        Add-Type -OutputType Library -OutputAssembly "$base\OptiScaler.dll" -TypeDefinition 'public class SrOptiStub {}'
    }
    [void][IO.Directory]::CreateDirectory((Split-Path -Parent $path))
    Copy-Item -LiteralPath "$base\OptiScaler.dll" -Destination $path -Force
}
$optiJunk = @('winmm.dll', 'OptiScaler.ini', 'OptiScaler.log', 'Remove_OptiScaler.bat', 'fakenvapi.ini', 'nvapi64.dll',
              'plugins\OptiPatcher.asi', 'OptiScaler\libxess.dll', 'OptiScaler\D3D12_OptiScaler\D3D12Core.dll')
function Add-OptiJunk ($bin) {
    foreach ($f in $optiJunk) { if ($f -eq 'winmm.dll') { New-OptiDll "$bin\$f" } else { W "$bin\$f" "left by OptiScaler: $f" } }
}
function Left-Junk ($bin) { @($optiJunk | Where-Object { Test-Path -LiteralPath "$bin\$_" }) }

$scenarios['S97_optiscaler_leftovers_no_install'] = {
    $s = New-Scenario 'S97_optiscaler_leftovers_no_install'
    $bin = "$($s.Root)\Anomaly\bin"
    W "$bin\dxgi.dll" 'ReShade'                      # not OptiScaler: stays
    $pre = Snap $s.Root
    Add-OptiJunk $bin
    $with = Snap $s.Root
    $c = Run "$($s.Pack)\uninstall.ps1" $s.Root @('-DryRun')
    Check ($c -eq 0 -and $script:lastOut -match 'winmm\.dll' -and -not (Compare-Snap $with (Snap $s.Root)).Count) "dry run lists them and changes nothing (got $c)"; Show-OnFail ($c -eq 0)
    $c = Run "$($s.Pack)\uninstall.ps1" $s.Root
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "only the OptiScaler files left; ReShade and other dlls stay"
    Check (-not (Test-Path -LiteralPath "$bin\OptiScaler") -and -not (Test-Path -LiteralPath "$bin\plugins")) "emptied folders removed"
    $kept = @(Get-ChildItem -LiteralPath "$($s.Root)\.slopray\recovery" -Recurse -File)
    Check ($kept.Count -eq $optiJunk.Count) "all of them are in the recovery folder ($($kept.Count))"
    Check (-not (Test-Path -LiteralPath "$($s.Root)\.slopray\record.json")) "no install record made"
    $c = Run "$($s.Pack)\uninstall.ps1" $s.Root
    Check ($c -eq 0 -and $script:lastOut -match 'nothing to do') "second run has nothing to do (got $c)"
    W "$bin\nvapi64.dll" 'no fakenvapi beside it'
    $c = Run "$($s.Pack)\uninstall.ps1" $s.Root
    Check (Test-Path -LiteralPath "$bin\nvapi64.dll") "nvapi64.dll without fakenvapi files stays"
}
$scenarios['S98_optiscaler_leftovers_uninstall'] = {
    $s = New-Scenario 'S98_optiscaler_leftovers_uninstall'
    $bin = "$($s.Root)\Anomaly\bin"
    $pre = Snap $s.Root
    New-OptiDll "$bin\dxgi.dll"                      # the player's own OptiScaler, from before Slop-Ray
    Add-OptiJunk $bin
    $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'NVIDIA GeForce RTX 3060')
    Check ($c -eq 0 -and (T "$bin\dxgi.dll") -eq 'optiscaler dll') "installed over it (got $c)"; Show-OnFail ($c -eq 0)
    W "$bin\OptiScaler.ini" 'changed in its menu'
    $c = Uninstall $s
    Check ($c -eq 0) "uninstall exit 0, complete (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "back to GAMMA, without the player's OptiScaler either"
    Check ((Left-Junk $bin).Count -eq 0 -and -not (Test-Path -LiteralPath "$bin\dxgi.dll")) "no OptiScaler file left: $(Left-Junk $bin)"
    Check ($script:lastOut -match 'OptiScaler file\(s\) to \.slopray\\recovery') "says where they went"
    $c = Uninstall $s
    Check ($c -eq 0 -and $script:lastOut -match 'already uninstalled') "second run has nothing to do (got $c)"; Show-OnFail ($c -eq 0)
    Add-OptiJunk $bin
    $c = Uninstall $s
    Check ($c -eq 0 -and (Left-Junk $bin).Count -eq 0) "leftovers that turn up later go on the next run (got $c)"; Show-OnFail ($c -eq 0)
    Assert-BackToOriginal $pre $s.Root "and nothing else moved"
}

$scenarios['S99_optiscaler_leftovers_install'] = {
    foreach ($gpu in 'NVIDIA GeForce RTX 5080', 'NVIDIA GeForce RTX 3060', 'AMD Radeon RX 7800 XT') {
        $card = ($gpu -split ' ')[-2] + ($gpu -split ' ')[-1]
        $s = New-Scenario "S99_optiscaler_leftovers_install_$card"
        $bin = "$($s.Root)\Anomaly\bin"
        $pre = Snap $s.Root
        $extra = @('-GpuName', $gpu); if ($gpu -like 'AMD*') { $extra += '-Amd' }
        Add-OptiJunk $bin
        New-OptiDll "$bin\version.dll"
        $with = Snap $s.Root
        $c = Run "$($s.Pack)\install.ps1" $s.Root ($extra + '-DryRun')
        Check ($c -eq 0 -and $script:lastOut -match 'winmm\.dll' -and -not (Compare-Snap $with (Snap $s.Root)).Count) "$card dry run lists them and changes nothing (got $c)"; Show-OnFail ($c -eq 0)
        $env:SLOPRAY_TEST_FAIL_AFTER = '9999'
        try { $c = Run "$($s.Pack)\install.ps1" $s.Root $extra } finally { $env:SLOPRAY_TEST_FAIL_AFTER = $null }
        Check ($c -eq 0) "$card install exit 0 (got $c)"; Show-OnFail ($c -eq 0)
        # RTX 30 installs the pack's OptiScaler: its ini is the pack's, every other leftover still goes
        $gone = @($optiJunk + 'version.dll' | Where-Object { $_ -ne 'OptiScaler.log' -and -not ($gpu -like '*3060' -and $_ -in 'OptiScaler.ini', 'OptiScaler\libxess.dll') })
        $left = @($gone | Where-Object { Test-Path -LiteralPath "$bin\$_" })
        Check ($left.Count -eq 0) "$card leftovers moved out of bin (still there: $left)"
        Check (Test-Path -LiteralPath "$bin\OptiScaler.log") "$card the log is left alone"
        Check (@(Get-ChildItem -LiteralPath "$($s.Root)\.slopray\recovery" -Recurse -File -Filter 'winmm.dll').Count -eq 1) "$card they are in the recovery folder"
        if ($gpu -like '*3060') { Check ((T "$bin\dxgi.dll") -eq 'optiscaler dll') "$card the pack's OptiScaler stays" }
        $c = Run "$($s.Pack)\install.ps1" $s.Root $extra
        Check ($c -eq 0 -and $script:lastOut -notmatch 'leftover file') "$card a second run has nothing to move, the pack's own files stay (got $c)"; Show-OnFail ($c -eq 0)
    }
    # an RTX 40/30 install, then the same folder on an RTX 50 (new card): the pack's recorded OptiScaler stays
    $s = New-Scenario 'S99_optiscaler_leftovers_install_newcard'
    $bin = "$($s.Root)\Anomaly\bin"
    $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'NVIDIA GeForce RTX 3060')
    W "$bin\OptiScaler.ini" 'changed in its menu'
    $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'NVIDIA GeForce RTX 5080')
    Check ($c -eq 0 -and (T "$bin\dxgi.dll") -eq 'optiscaler dll' -and (T "$bin\OptiScaler.ini") -eq 'changed in its menu' -and
           $script:lastOut -match 'still in Anomaly\\bin') "recorded files stay, with the same note as before (got $c)"; Show-OnFail ($c -eq 0)
    # a failed install puts the moved leftovers back
    $s = New-Scenario 'S99_optiscaler_leftovers_install_rollback'
    Add-OptiJunk "$($s.Root)\Anomaly\bin"
    $pre = Snap $s.Root
    $env:SLOPRAY_TEST_FAIL_AFTER = '16'               # after the leftovers moved, in the MO2 mods
    try { $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'NVIDIA GeForce RTX 5080') } finally { $env:SLOPRAY_TEST_FAIL_AFTER = $null }
    Check ($c -ne 0 -and $script:lastOut -match 'leftover OptiScaler files') "stopped after the leftovers moved (got $c)"; Show-OnFail ($c -ne 0)
    Assert-BackToOriginal $pre $s.Root "a failed install puts the leftovers back"
}

# the pack's real AMD files (STEP 8 zips, Python, model tools, the STEP 6 NVIDIA DLL): a real model build,
# only when SLOPRAY_AMD_ZIPS names that STEP 8 folder
if ($env:SLOPRAY_AMD_ZIPS) { $scenarios['S93_amd_real_zips'] = {
    $s = New-Scenario "S93_amd_real_zips"
    $s8 = "$($s.Pack)\STEP 8 - AMD DLSS 5"; $bin = "$($s.Root)\Anomaly\bin"
    [void][IO.Directory]::CreateDirectory($s8)
    foreach ($f in 'AMDNR-Mochi-*.zip', 'python-*-embed-amd64.zip', 'model.sha256') { Copy-Item -Path "$env:SLOPRAY_AMD_ZIPS\$f" -Destination $s8 }
    Copy-Item -Path "$env:SLOPRAY_AMD_ZIPS\linux-model-tools" -Destination $s8 -Recurse
    $dll = Get-Item -Path "$env:SLOPRAY_AMD_ZIPS\..\STEP 6*\nvngx_dlssnr.dll"
    Copy-Item -LiteralPath $dll.FullName -Destination (Get-ChildItem -LiteralPath $s.Pack -Directory -Filter 'STEP 6*')[0].FullName -Force
    $pre = Snap $s.Root
    $t = [Diagnostics.Stopwatch]::StartNew()
    $c = Run "$($s.Pack)\install.ps1" $s.Root @('-GpuName', 'AMD Radeon RX 9070 XT', '-Amd', '-AmdDlss5')
    Write-Host "    install: $([int]$t.Elapsed.TotalSeconds) s"
    Check ($c -eq 0) "exit 0 (got $c)"; Show-OnFail ($c -eq 0)
    foreach ($l in Get-Content -LiteralPath "$s8\model.sha256") {
        $h, $f = $l.Trim() -split '\s+', 2
        Check ((Test-Path -LiteralPath "$bin\dlssnr-amd\$f") -and (Get-FileHash -LiteralPath "$bin\dlssnr-amd\$f").Hash -eq $h) "$f installed, exactly the tested model"
    }
    $n = @(Get-ChildItem -LiteralPath "$bin\dlssnr-amd" -Recurse -File).Count
    Check ($n -gt 2900 -and -not (Test-Path -LiteralPath "$bin\dxgi.dll") -and (Test-Path -LiteralPath "$bin\MochizukiNrRuntime.dll")) "all runtime files placed ($n in dlssnr-amd)"
    $t.Restart(); $c = Uninstall $s; Write-Host "    uninstall: $([int]$t.Elapsed.TotalSeconds) s"
    Assert-BackToOriginal $pre $s.Root "uninstall removes all of it"
} }

# --- run ---------------------------------------------------------------------
Write-Host "Slop-Ray installer tests in $base"
foreach ($k in $scenarios.Keys) {
    if ($Only -and $k -notlike "$Only*") { continue }
    try { & $scenarios[$k] } catch { $script:failed.Add("$k crashed: $($_.Exception.Message) $($_.InvocationInfo.PositionMessage)"); Write-Host "    CRASH: $($_.Exception.Message)" -ForegroundColor Red }
}
Write-Host ""
Write-Host "passed checks: $passed   failed: $($failed.Count)"
foreach ($f in $failed) { Write-Host "  $f" -ForegroundColor Red }
if (-not $Keep -and -not $failed.Count) {
    # only our own %TEMP% test folder
    cmd /c rmdir /s /q "$base" | Out-Null
} else { Write-Host "fixtures kept in $base" }
exit $(if ($failed.Count) { 1 } else { 0 })
