# iPad Browser untuk GTA SA / SA-MP (Chromium di dalam game)

Isi proyek:
- `src/main.cpp`   : ASI (C++) yang menanam Chromium (CEF) ke dalam game
- `src/helper.cpp` : proses anak CEF
- `lua/ipad_browser.lua` : script MoonLoader (`/ipad`, `/yt`, `/dc`, `/sp`)
- `web/home.html`  : layar home ala iPad
- `.github/workflows/build.yml` : build otomatis di GitHub (lu tidak perlu compiler)

## 1. Build lewat GitHub (sekali jalan)
1. Buat akun GitHub, lalu buat repository baru (kosong, boleh private).
2. Upload SEMUA isi folder ini ke repository (tombol "Add file" > "Upload files").
   Pastikan folder `.github` ikut ke-upload. Kalau tidak ikut: "Add file" > "Create new file",
   ketik nama `.github/workflows/build.yml` lalu paste isi file `build.yml` dari zip.
3. Buka tab **Actions**. Workflow `build-ipad-asi` jalan otomatis (atau klik **Run workflow**).
4. Tunggu selesai (sekitar 10-20 menit). Kalau hijau, buka run-nya dan download **Artifacts > ipad-browser**.
   Kalau merah, klik run-nya, salin log error-nya, kirim ke gue.

## 2. Pasang di game
Dari hasil download (`ipad-browser`):
- `ipadcef.asi` dan folder `ipadcef/` -> taruh di folder GTA (sebelah `gta_sa.exe`)
- `moonloader/ipad_browser.lua` -> taruh di folder `moonloader` di GTA

Butuh: ASI Loader, MoonLoader, SAMPFUNCS (untuk `sampRegisterChatCommand`), GTA SA 1.0 US.

## 3. Pakai
- `/ipad` buka/tutup, `/yt`, `/dc`, `/sp`, `/ipad url <link>`
- ESC sembunyikan, F1 home, F5 reload, Alt+Kiri/Kanan mundur/maju

## Kalau error
Kirim ke gue isi file ini (di folder GTA):
- `ipadcef\asi.log`  (log ASI)
- `ipadcef\cef.log`  (log Chromium)
- `moonloader\moonloader.log`
Dan jelaskan: crash saat apa, atau layar iPad kosong/hitam, atau tidak muncul sama sekali.

## Batasan
- Spotify web player butuh DRM Widevine yang tidak ikut CEF standar, jadi kemungkinan tidak bisa memutar lagu.
- Render software (GPU dimatikan demi stabil), jadi video berat bisa patah-patah.
- Beberapa server melarang ASI/DLL tambahan. Pakai di server yang mengizinkan.
