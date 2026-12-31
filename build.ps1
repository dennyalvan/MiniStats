$ErrorActionPreference = 'Stop'
$bin = Join-Path $PSScriptRoot '..\toolchain\w64devkit\bin'
if (Test-Path "$bin\gcc.exe") { $env:Path = "$bin;$env:Path" }
elseif (-not (Get-Command gcc -ErrorAction SilentlyContinue)) { throw "gcc tidak ditemukan di PATH maupun di $bin" }
Set-Location $PSScriptRoot
windres app.rc -O coff -o app.res
if ($LASTEXITCODE) { throw 'windres gagal' }
gcc main.c sensors.c apps.c app.res -o MiniStats.exe -Os -s -Wall -Wextra -Wno-missing-field-initializers -Wno-strict-aliasing -municode -mwindows -ffunction-sections -fdata-sections '-Wl,--gc-sections' -lgdi32 -luser32 -lshell32 -ladvapi32 -liphlpapi -lpowrprof -lsetupapi -lcfgmgr32 -lgdiplus -ldwmapi -lpsapi -lole32 -loleaut32 -luuid
if ($LASTEXITCODE) { throw 'gcc gagal' }
Remove-Item app.res
'MiniStats.exe: {0:N0} KB' -f ((Get-Item MiniStats.exe).Length / 1KB)
