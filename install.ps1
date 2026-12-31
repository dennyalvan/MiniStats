# Build, pasang ke Program Files, daftarkan autostart (admin), lalu jalankan ulang.
# Dipasang di Program Files supaya exe yang berjalan sebagai admin tidak bisa ditimpa program biasa.
param([switch]$Elevated)
$ErrorActionPreference = 'Stop'
$dest = Join-Path $env:ProgramFiles 'MiniStats'
if (-not $Elevated) {
    & (Join-Path $PSScriptRoot 'build.ps1')
    $p = Start-Process powershell -Verb RunAs -Wait -PassThru -WindowStyle Hidden -ArgumentList `
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-Elevated'
    if ($p.ExitCode) { throw "pemasangan gagal (kode $($p.ExitCode))" }
    "Terpasang di $dest dan sudah dijalankan."
    return
}
Get-Process MiniStats, MiniStats.old -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 1
New-Item -ItemType Directory -Force $dest | Out-Null
Copy-Item (Join-Path $PSScriptRoot 'MiniStats.exe') $dest -Force
$lnk = (New-Object -ComObject WScript.Shell).CreateShortcut("$env:ProgramData\Microsoft\Windows\Start Menu\Programs\MiniStats.lnk")
$lnk.TargetPath = "$dest\MiniStats.exe"
$lnk.Save()
$p = Start-Process "$dest\MiniStats.exe" -ArgumentList '--autostart' -Wait -PassThru
if ($p.ExitCode) { exit 2 }
Start-ScheduledTask -TaskName MiniStats