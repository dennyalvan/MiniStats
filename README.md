# MiniStats

Monitor sistem ringan untuk Windows 10/11, ditulis dengan C (Win32 murni). Terinspirasi dari
[exelban/stats](https://github.com/exelban/stats) untuk macOS.

## Pakai

Jalankan `MiniStats.exe` dari Explorer. Tidak perlu instalasi dan tidak perlu hak admin.

- **Widget di taskbar** (di kiri area tray): klik untuk membuka popup modul, klik kanan untuk menu.
  Kalau ikon aplikasi makin banyak, widget paling kiri disembunyikan dulu agar tidak menimpa ikon.
- **Popup**: ikon roda gigi membuka pengaturan modul; klik di luar atau Esc menutup.
- **Tabel 10 proses** (di semua popup): kolom CPU, RAM dan I/O, klik judul kolom untuk mengurutkan.
  Urutan terkunci selama kursor di atas tabel atau ada baris dipilih. Pilih baris lalu klik
  **Force quit** untuk mematikan semua proses bernama sama beserta seluruh sub-prosesnya sekaligus (data yang belum disimpan hilang).
  Proses inti Windows dikunci.
- **Ikon tray**: klik kiri membuka popup CPU, klik kanan untuk menu.
- **Pengaturan**: modul yang tampil, angka RAM (persen atau GB terpakai, di halaman RAM), batas dan warna peringatan CPU/RAM (di halaman CPU dan RAM), mode gelap
  popup, jalankan saat Windows mulai, interval, dan bahasa (Indonesia atau Inggris, di halaman Umum). Warna widget mengikuti taskbar. Huruf memakai Segoe UI Variable Display.

Windows 11 tidak punya API resmi untuk widget di taskbar, jadi widget ditempel sebagai jendela anak
di taskbar utama. Pembaruan Windows bisa mengubah cara ini.

Menghapus: matikan "Jalankan saat Windows mulai", keluar, hapus exe. Pengaturan tersimpan di
registry `HKCU\Software\MiniStats`.
## Sumber data

| Data | Sumber |
|---|---|
| CPU total dan per core | `NtQuerySystemInformation` |
| Suhu CPU, kipas, suhu GPU di bar | driver `ATKACPI` (hanya laptop ASUS, perintah baca saja) |
| Beban, VRAM, daya GPU | `nvml.dll` (NVIDIA), di proses pembantu saat popup terbuka |
| Suhu CPU dan CCD terpanas (AMD Ryzen) | driver [PawnIO](https://pawnio.eu/) (pasang terpisah), modul `AMDFamily17` |
| RAM, disk, jaringan, baterai | API Windows standar |

Di PC AMD Ryzen non-ASUS, suhu CPU butuh driver PawnIO terpasang; kipas tidak ditampilkan. `pawnio/AMDFamily17.bin`
berasal dari [PawnIO.Modules](https://github.com/namazso/PawnIO.Modules) 0.2.12 (LGPL-2.1, lihat `pawnio/COPYING`).

## Build

```powershell
.\build.ps1
```

Butuh [w64devkit](https://github.com/skeeto/w64devkit): `gcc` di PATH, atau folder `..\toolchain\w64devkit`.

## Hak administrator

MiniStats selalu berjalan sebagai administrator, sehingga Force quit juga bisa mematikan layanan dan proses
admin (proses inti Windows tetap dikunci). Pasang atau perbarui dengan:

    powershell -ExecutionPolicy Bypass -File .\install.ps1

Skrip ini membangun, menyalin ke `C:\Program Files\MiniStats`, mendaftarkan autostart di Task Scheduler,
lalu menjalankan ulang. Windows meminta persetujuan UAC sekali.
