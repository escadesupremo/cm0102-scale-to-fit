# CM 01/02 Scale To Fit: installs/removes the scaler (ddraw.dll + Screen Mode Full) and the
# freeze fix (a patch to cm0102.exe), together or one of them.
#   scale.ps1 install|uninstall|status [GameFolder] [-Parts both|scaler|freezefix]
# Without -Parts, install and uninstall ask. Without a game folder it looks in the folder this
# package is in, then in the usual install folders, and asks if it finds none.
param(
    [Parameter(Mandatory = $true)][ValidateSet('install', 'uninstall', 'status')][string]$Action,
    [string]$GameDir = '',
    [ValidateSet('', 'both', 'scaler', 'freezefix')][string]$Parts = ''
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$src  = Join-Path $here 'files'

function Fail($msg) { Write-Host ''; Write-Host "ERROR: $msg" -ForegroundColor Red; exit 1 }

function Test-Game($dir) { $dir -and (Test-Path (Join-Path $dir 'cm0102.exe')) }

function Find-Game {
    $candidates = @(
        (Split-Path -Parent $here),
        $here,
        "${env:ProgramFiles(x86)}\Championship Manager 01-02",
        "$env:ProgramFiles\Championship Manager 01-02",
        'C:\Championship Manager 01-02',
        'C:\Games\Championship Manager 01-02'
    )
    foreach ($d in $candidates) { if (Test-Game $d) { return (Resolve-Path $d).Path } }

    Add-Type -AssemblyName System.Windows.Forms
    $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
    $dlg.Description = 'Pick the Championship Manager 01-02 folder (the one with cm0102.exe in it)'
    $dlg.ShowNewFolderButton = $false
    if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK -and (Test-Game $dlg.SelectedPath)) {
        return $dlg.SelectedPath
    }
    return $null
}

if (-not $GameDir) { $GameDir = Find-Game }
if (-not (Test-Game $GameDir)) { Fail 'Could not find cm0102.exe. Run it again and pick the game folder, or pass the folder: scale.ps1 install "D:\Games\Championship Manager 01-02"' }

$exe    = Join-Path $GameDir 'cm0102.exe'
$cfg    = Join-Path $GameDir 'game.cfg'
$dll    = Join-Path $GameDir 'ddraw.dll'
$ini    = Join-Path $GameDir 'ddraw.ini'
$shd    = Join-Path $GameDir 'Shaders'
$ourDll = (Get-FileHash (Join-Path $src 'ddraw.dll') -Algorithm SHA256).Hash
$mark   = Join-Path $GameDir 'ddraw.scale-to-fit'   # written on install: the DLL here is ours

# ------------------------------------------------------------------ scaler

# game.cfg: the dword at offset 4 holds the options; bit 0x8 = Screen Mode Full, bit 0x10 = Windowed
function Get-Mode {
    $b = [IO.File]::ReadAllBytes($cfg)
    $f = [BitConverter]::ToUInt32($b, 4)
    if ($f -band 0x8) { 'Full' } elseif ($f -band 0x10) { 'Windowed' } else { 'unknown' }
}
function Set-Mode($mode) {
    $b = [IO.File]::ReadAllBytes($cfg)
    $f = [BitConverter]::ToUInt32($b, 4)
    $bit = if ($mode -eq 'Full') { 0x8 } else { 0x10 }
    $n = ($f -band (-bnot 0x18)) -bor $bit
    [BitConverter]::GetBytes([uint32]$n).CopyTo($b, 4)
    [IO.File]::WriteAllBytes($cfg, $b)
}
function Get-DllHash { if (Test-Path $dll) { (Get-FileHash $dll -Algorithm SHA256).Hash } else { '' } }
function Test-Installed { (Get-DllHash) -eq $ourDll }
# ours = this build, or an earlier build of this package (the mark file holds the hash it installed)
function Test-Ours {
    $h = Get-DllHash
    if (-not $h) { return $false }
    if ($h -eq $ourDll) { return $true }
    (Test-Path $mark) -and ((Get-Content $mark -ErrorAction SilentlyContinue | Select-Object -First 1) -eq $h)
}

function Install-Scaler {
    if ((Test-Path $dll) -and -not (Test-Ours)) {
        Copy-Item $dll "$dll.before-scale" -Force
        Write-Host '  Kept the ddraw.dll that was there as ddraw.dll.before-scale'
        if (Test-Path $ini) { Copy-Item $ini "$ini.before-scale" -Force }
    }
    if (-not (Test-Path "$cfg.before-scale")) { Copy-Item $cfg "$cfg.before-scale" }
    Copy-Item (Join-Path $src 'ddraw.dll') $dll -Force
    Copy-Item (Join-Path $src 'ddraw.ini') $ini -Force
    Copy-Item (Join-Path $src 'Shaders') $GameDir -Recurse -Force
    Set-Content -Path $mark -Value $ourDll -Encoding ASCII
    Set-Mode 'Full'
    if (-not (Test-Installed) -or (Get-Mode) -ne 'Full') { Fail 'The scaler install did not verify.' }
    Write-Host '  Scaling installed (Screen Mode set to Full).' -ForegroundColor Green
}

function Remove-Scaler {
    if (-not (Test-Ours)) { Write-Host '  The scaler is not installed here; leaving any ddraw files alone.'; return }
    Remove-Item $dll -Force
    if (Test-Path $ini) { Remove-Item $ini -Force }
    # only the shader files this package put there; folders are removed when left empty
    foreach ($f in Get-ChildItem (Join-Path $src 'Shaders') -Recurse -File) {
        $rel = $f.FullName.Substring((Join-Path $src 'Shaders').Length).TrimStart('\')
        $p = Join-Path $shd $rel
        if (Test-Path $p) { Remove-Item $p -Force }
    }
    foreach ($d in @((Join-Path $shd 'interpolation'), $shd)) {
        if ((Test-Path $d) -and -not (Get-ChildItem $d -Force)) { Remove-Item $d -Force }
    }
    if (Test-Path $mark) { Remove-Item $mark -Force }
    if (Test-Path "$dll.before-scale") { Move-Item "$dll.before-scale" $dll -Force; Write-Host '  Put back the earlier ddraw.dll' }
    if (Test-Path "$ini.before-scale") { Move-Item "$ini.before-scale" $ini -Force }
    Set-Mode 'Windowed'
    Write-Host '  Scaling removed (Screen Mode back to Windowed).' -ForegroundColor Green
}

# ------------------------------------------------------------------ freeze fix
# freeze-fix.json (written by freeze-fix\histfix.py) has one table per kind of cm0102.exe
# (3.9.68 patched with the CM0102 Patcher, and 3.9.68 as released): the places the fix changes,
# each with the bytes it must have now and the bytes the fix puts there. Every place must match
# before anything is written, so any exe it wasn't made for is left alone. Places marked
# keep_if_used (two section sizes in the PE header) count either way, and are only put back on
# removal while nothing else has code in that free space.

$fixTable = Get-Content (Join-Path $here 'freeze-fix.json') -Raw | ConvertFrom-Json
function ConvertFrom-Hex([string]$h) {
    $b = New-Object byte[] ($h.Length / 2)
    for ($i = 0; $i -lt $b.Length; $i++) { $b[$i] = [Convert]::ToByte($h.Substring(2 * $i, 2), 16) }
    , $b
}
$fixVariants = @(foreach ($v in $fixTable.variants) {
    [pscustomobject]@{ name = $v.name; patches = @(foreach ($e in $v.patches) {
        [pscustomobject]@{ va = [int64]$e.va; old = (ConvertFrom-Hex $e.old); new = (ConvertFrom-Hex $e.new)
                           keep = $(if ($e.keep_if_used) { @([int64]$e.keep_if_used[0], [int64]$e.keep_if_used[1]) } else { $null }) }
    }) }
})

# the exe's layout: image base, header size and sections, or $null if it isn't a PE file
function Get-Layout([byte[]]$d) {
    if ($d.Length -lt 0x400 -or $d[0] -ne 0x4D -or $d[1] -ne 0x5A) { return $null }
    $pe = [BitConverter]::ToInt32($d, 0x3C)
    if ($pe -lt 0 -or $pe + 0x100 -gt $d.Length -or [BitConverter]::ToUInt32($d, $pe) -ne 0x4550) { return $null }
    $nsec = [BitConverter]::ToUInt16($d, $pe + 6)
    $opt = [BitConverter]::ToUInt16($d, $pe + 20)
    $base = [int64][BitConverter]::ToUInt32($d, $pe + 52)
    if ($pe + 24 + $opt + 40 * $nsec -gt $d.Length) { return $null }
    $secs = @(for ($i = 0; $i -lt $nsec; $i++) {
        $o = $pe + 24 + $opt + 40 * $i
        [pscustomobject]@{ va = $base + [BitConverter]::ToUInt32($d, $o + 12)
                           rsize = [int64][BitConverter]::ToUInt32($d, $o + 16)
                           rptr = [int64][BitConverter]::ToUInt32($d, $o + 20) }
    })
    [pscustomobject]@{ base = $base; headers = [int64][BitConverter]::ToUInt32($d, $pe + 84); secs = $secs; len = $d.Length }
}
# file offset of n bytes at a VA (the PE header or a section's file data), or $null
function Get-Off($L, [int64]$va, [int64]$n) {
    $off = $null
    if ($va -ge $L.base -and $va + $n -le $L.base + $L.headers) { $off = $va - $L.base }
    else {
        foreach ($s in $L.secs) {
            if ($va -ge $s.va -and $va + $n -le $s.va + $s.rsize) { $off = $s.rptr + ($va - $s.va); break }
        }
    }
    if ($null -ne $off -and $off + $n -le $L.len) { $off } else { $null }
}
function Test-BytesAt([byte[]]$d, [int64]$off, [byte[]]$b) {
    for ($i = 0; $i -lt $b.Length; $i++) { if ($d[$off + $i] -ne $b[$i]) { return $false } }
    $true
}
# 'original', 'patched', 'mixed' or 'foreign' for one table
function Get-VariantState([byte[]]$d, $L, $v) {
    $o = 0; $p = 0
    foreach ($e in $v.patches) {
        $off = Get-Off $L $e.va $e.old.Length
        if ($null -eq $off) { return 'foreign' }
        if (Test-BytesAt $d $off $e.old) { if (-not $e.keep) { $o++ } }
        elseif (Test-BytesAt $d $off $e.new) { if (-not $e.keep) { $p++ } }
        else { return 'foreign' }
    }
    if ($p -eq 0) { 'original' } elseif ($o -eq 0) { 'patched' } else { 'mixed' }
}
# .state ('original', 'patched', 'mixed' or 'foreign') and .variant (the table it is about)
function Get-FixState([byte[]]$d) {
    $L = Get-Layout $d
    if ($null -ne $L) {
        $found = @(foreach ($v in $fixVariants) { [pscustomobject]@{ state = (Get-VariantState $d $L $v); variant = $v } })
        foreach ($want in 'patched', 'mixed', 'original') {
            $f = $found | Where-Object { $_.state -eq $want } | Select-Object -First 1
            if ($f) { return $f }
        }
    }
    [pscustomobject]@{ state = 'foreign'; variant = $null }
}
function Get-FixText($fs) {
    switch ($fs.state) {
        'patched'  { "installed ($($fs.variant.name))" }
        'original' { 'not installed' }
        'mixed'    { 'partly applied - put cm0102.exe.histfix-backup back as cm0102.exe' }
        default    { "can't be used with this cm0102.exe (it needs version 3.9.68)" }
    }
}

function Set-FreezeFix([bool]$apply) {
    $d = [IO.File]::ReadAllBytes($exe)
    $fs = Get-FixState $d
    if ($apply -and $fs.state -eq 'patched') { Write-Host '  Freeze fix already installed.'; return }
    if (-not $apply -and $fs.state -eq 'original') { Write-Host '  Freeze fix not installed; nothing to remove.'; return }
    if ($fs.state -ne $(if ($apply) { 'original' } else { 'patched' })) { Write-Host "  Freeze fix: $(Get-FixText $fs). Left alone." -ForegroundColor Yellow; return }

    $bak = "$exe.histfix-backup"
    if ($apply -and -not (Test-Path $bak)) { Copy-Item $exe $bak; Write-Host '  Kept a copy of cm0102.exe as cm0102.exe.histfix-backup' }
    $L = Get-Layout $d
    $kept = $false
    foreach ($e in $fs.variant.patches) {
        if (-not $apply -and $e.keep) { continue }
        $b = if ($apply) { $e.new } else { $e.old }
        [Array]::Copy($b, 0, $d, (Get-Off $L $e.va $b.Length), $b.Length)
    }
    if (-not $apply) {
        # the section sizes go back only while nothing else (e.g. the CM0102 Patcher) has code there
        foreach ($e in @($fs.variant.patches | Where-Object { $_.keep })) {
            $lo = Get-Off $L $e.keep[0] ($e.keep[1] - $e.keep[0])
            $used = $false
            for ($i = 0; $i -lt $e.keep[1] - $e.keep[0]; $i++) { if ($d[$lo + $i] -ne 0) { $used = $true; break } }
            if ($used) { $kept = $true; continue }
            [Array]::Copy($e.old, 0, $d, (Get-Off $L $e.va $e.old.Length), $e.old.Length)
        }
    }
    $tmp = "$exe.histfix-tmp"
    [IO.File]::WriteAllBytes($tmp, $d)
    Move-Item $tmp $exe -Force
    $now = Get-FixState ([IO.File]::ReadAllBytes($exe))
    if ($now.state -ne $(if ($apply) { 'patched' } else { 'original' })) { Fail "The freeze fix did not verify (cm0102.exe is now: $(Get-FixText $now))." }
    if ($apply) { Write-Host '  Freeze fix installed.' -ForegroundColor Green }
    elseif ($kept) { Write-Host '  Freeze fix removed (two section sizes in the exe header stay as they are: other patches need them).' -ForegroundColor Green }
    else { Write-Host '  Freeze fix removed (cm0102.exe is back as it was).' -ForegroundColor Green }
}

# ------------------------------------------------------------------ main

# a running game keeps cm0102.exe (and its ddraw.dll) open; a file nobody holds opens exclusively
function Test-InUse($path) {
    if (-not (Test-Path $path)) { return $false }
    try { $f = [IO.File]::Open($path, 'Open', 'ReadWrite', 'None'); $f.Close(); $false }
    catch [System.IO.IOException] { $true }
    catch { $false }
}

if (-not (Test-Path $cfg)) { Fail "game.cfg not found in $GameDir - start the game once first, then run this again" }

$fixState = Get-FixState ([IO.File]::ReadAllBytes($exe))
$fixFits = $fixState.state -eq 'original' -or $fixState.state -eq 'patched'
Write-Host "Game folder : $GameDir"
Write-Host ("Scaling     : " + $(if (Test-Installed) { 'installed' } elseif (Test-Ours) { 'installed (older build - install again to update)' } elseif (Test-Path $dll) { 'not installed (there is another ddraw.dll)' } else { 'not installed' }))
Write-Host ("Screen Mode : " + (Get-Mode))
Write-Host ("Freeze fix  : " + (Get-FixText $fixState))
if ($Action -eq 'status') { exit 0 }

if ((Test-InUse $exe) -or (Test-InUse $dll)) { Fail 'The game is running. Exit Championship Manager first, then run this again.' }

if (-not $Parts) {
    if (-not $fixFits) {
        $Parts = 'scaler'
        if ($Action -eq 'install') { Write-Host ''; Write-Host 'The freeze fix does not fit this cm0102.exe, so only the scaling is installed.' -ForegroundColor Yellow }
    }
    else {
        $verb = if ($Action -eq 'install') { 'install' } else { 'remove' }
        Write-Host ''
        Write-Host "What do you want to $($verb)?"
        Write-Host '  [1] Both: scaling and the freeze fix'
        Write-Host '  [2] Scaling only'
        Write-Host '  [3] Freeze fix only'
        $k = Read-Host 'Press 1, 2 or 3, then Enter'
        switch ($k.Trim()) {
            '1' { $Parts = 'both' }
            '2' { $Parts = 'scaler' }
            '3' { $Parts = 'freezefix' }
            default { Write-Host 'Nothing changed.'; exit 0 }
        }
    }
}

Write-Host ''
if ($Parts -eq 'both' -or $Parts -eq 'scaler') {
    if ($Action -eq 'install') { Install-Scaler } else { Remove-Scaler }
}
if ($Parts -eq 'both' -or $Parts -eq 'freezefix') {
    Set-FreezeFix ($Action -eq 'install')
}

Write-Host ''
if ($Action -eq 'install') {
    Write-Host 'Done. Start the game as usual.' -ForegroundColor Green
    if (Test-Installed) { Write-Host 'It opens in an 800x600 window: drag an edge or corner to resize it, or click Maximize. Alt+Enter = full screen.' }
}
else { Write-Host 'Done.' -ForegroundColor Green }
