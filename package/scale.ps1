# CM 01/02 Scale To Fit: installs/removes the scaler and switches the game's Screen Mode.
#   scale.ps1 install|uninstall|status [GameFolder]
# Without a game folder it looks in the folder this package is in, then in the usual install
# folders, and asks if it finds none.
param(
    [Parameter(Mandatory = $true)][ValidateSet('install', 'uninstall', 'status')][string]$Action,
    [string]$GameDir = ''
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

if (-not (Test-Path $cfg)) { Fail "game.cfg not found in $GameDir - start the game once first, then run this again" }

Write-Host "Game folder : $GameDir"
Write-Host ("Scaler      : " + $(if (Test-Installed) { 'installed' } elseif (Test-Ours) { 'installed (older build - run install.cmd to update)' } elseif (Test-Path $dll) { 'not installed (there is another ddraw.dll)' } else { 'not installed' }))
Write-Host ("Screen Mode : " + (Get-Mode))
if ($Action -eq 'status') { exit 0 }

if (Get-Process -Name cm0102 -ErrorAction SilentlyContinue) { Fail 'The game is running. Exit Championship Manager first, then run this again.' }

if ($Action -eq 'install') {
    if ((Test-Path $dll) -and -not (Test-Ours)) {
        Copy-Item $dll "$dll.before-scale" -Force
        Write-Host 'Kept the ddraw.dll that was there as ddraw.dll.before-scale'
        if (Test-Path $ini) { Copy-Item $ini "$ini.before-scale" -Force }
    }
    if (-not (Test-Path "$cfg.before-scale")) { Copy-Item $cfg "$cfg.before-scale" }
    Copy-Item (Join-Path $src 'ddraw.dll') $dll -Force
    Copy-Item (Join-Path $src 'ddraw.ini') $ini -Force
    Copy-Item (Join-Path $src 'Shaders') $GameDir -Recurse -Force
    Set-Content -Path $mark -Value $ourDll -Encoding ASCII
    Set-Mode 'Full'
    if (-not (Test-Installed) -or (Get-Mode) -ne 'Full') { Fail 'Install did not verify.' }
    Write-Host ''
    Write-Host 'Done. Start the game as usual: it opens in an 800x600 window.' -ForegroundColor Green
    Write-Host 'Drag an edge or corner to resize it, or click Maximize. Alt+Enter = full screen.'
}
else {
    if (Test-Ours) {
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
        if (Test-Path "$dll.before-scale") { Move-Item "$dll.before-scale" $dll -Force; Write-Host 'Put back the earlier ddraw.dll' }
        if (Test-Path "$ini.before-scale") { Move-Item "$ini.before-scale" $ini -Force }
    }
    else { Write-Host 'The scaler is not installed here; leaving any ddraw files alone.' }
    Set-Mode 'Windowed'
    Write-Host ''
    Write-Host 'Removed. The game is back to its own 800x600 window (Screen Mode: Windowed).' -ForegroundColor Green
}
