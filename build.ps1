# Builds ddraw.dll and the release: dist\CM0102 Scale To Fit\ and dist\CM0102-Scale-To-Fit-<version>.zip
#   powershell -ExecutionPolicy Bypass -File build.ps1
# Needs Python 3 with the zig compiler package:  python -m pip install ziglang
# (The cnc-ddraw Makefile with i686-w64-mingw32-gcc builds the same ddraw.dll.)
$ErrorActionPreference = 'Stop'
$version = '1.0.1'
$root    = $PSScriptRoot
$src     = Join-Path $root 'cnc-ddraw'
$dist    = Join-Path $root 'dist'
$out     = Join-Path $dist 'CM0102 Scale To Fit'
$zip     = Join-Path $dist "CM0102-Scale-To-Fit-$version.zip"

if (Test-Path $dist) { Remove-Item $dist -Recurse -Force }
New-Item -ItemType Directory -Force (Join-Path $dist 'obj') | Out-Null

$sources = Get-ChildItem (Join-Path $src 'src') -Recurse -Filter *.c | ForEach-Object { $_.FullName }
Push-Location $src
try {
    & python -m ziglang cc -target x86-windows-gnu -Iinc -O2 -std=c99 -Wall -Wno-unknown-pragmas -shared -s `
        @sources res.rc exports.def -lgdi32 -lwinmm -lole32 -lmsimg32 -lavifil32 -luuid `
        -o (Join-Path $dist 'obj\ddraw.dll')
    if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
}
finally { Pop-Location }

Copy-Item (Join-Path $root 'package') $out -Recurse
Copy-Item (Join-Path $dist 'obj\ddraw.dll') (Join-Path $out 'files\ddraw.dll')
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $out 'LICENSE.txt')
Copy-Item (Join-Path $root 'RELEASE_NOTES.md') (Join-Path $out 'RELEASE NOTES.txt')
Remove-Item (Join-Path $dist 'obj') -Recurse -Force

Compress-Archive -Path $out -DestinationPath $zip
$hash = (Get-FileHash (Join-Path $out 'files\ddraw.dll') -Algorithm SHA256).Hash
Write-Host "Built $zip"
Write-Host "ddraw.dll SHA256 $hash"
