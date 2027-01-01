# YunPloPrem

Aplikasi Windows untuk membuat video 60 fps menjadi 120-960 fps dengan AI, terutama untuk AMV. C++20, berjalan di GPU NVIDIA RTX.

**Status: v0.5.1.** AVI tanpa kompresi, ProRes, dan format edit lain bisa langsung dipakai. Jendela dan setup tersedia dalam 12 bahasa. Penjaga teks ditunda.

![Jendela YunPloPrem](docs/gambar/tahap-2-jendela.jpg)

| Bagian | Berkas | Status |
|---|---|---|
| Baca video di GPU | `src/video_in.*` | selesai |
| Deteksi cut, frame ganda, dan urutan frame | `src/timeline.*` | selesai |
| Peredam bentuk yang meloncat | `src/soften.*` | selesai |
| Mesin AI: VFG High (bawaan), VFG Medium, RIFE | `src/engine.*`, `src/vfg_engine.*`, `src/rife_engine.*` | selesai |
| Simpan video, suara, dan batas ukuran | `src/video_out.*` | selesai |
| Program baris perintah | `src/main.cpp`, `src/pipeline.*` | selesai |
| Antrean | `src/queue.*`, `src/worker.*` | selesai |
| Pratinjau | `src/serve.*`, `src/player.*`, `src/picture.*`, `src/viewer.*` | selesai |
| Jendela dan Pengaturan | `src/app.cpp`, `src/ui*.cpp`, `src/prefs.*` | selesai |
| Terjemahan | `src/bahasa.*`, `src/bahasa/*.txt`, `setup/pesan.iss` | 12 bahasa, hasil terjemahan AI, belum diperiksa penutur asli |

- Riset fitur jendela dan Pengaturan: [docs/riset-fitur-aplikasi.md](docs/riset-fitur-aplikasi.md)
- Audit: [docs/audit-v0.4.0.md](docs/audit-v0.4.0.md)
- Riwayat versi: [CHANGELOG.md](CHANGELOG.md)

## Pakai

Jalur suara lain di klip, misalnya mikrofon OBS, ikut disimpan semuanya; program edit membacanya sebagai trek terpisah.

Buka `rilis\YunPloPrem\YunPloPrem.exe` (buat foldernya dulu dengan `.\build.ps1 rilis`), seret klip atau folder ke jendelanya, lalu tekan "Mulai render". Untuk melihat hasilnya dulu, tekan "Uji 1 detik": satu detik dari posisi putar dirender lalu langsung diputar, dan pita frame di bawahnya menunjukkan frame mana yang asli (putih), buatan AI (biru), atau ditahan (abu-abu). Setelah selesai, geser garis di gambar untuk membandingkan asli dan hasil; Spasi memutar, panah memindah satu frame. Semua pintasan ada di Pengaturan (roda gigi di kanan atas).

Tanpa jendela:

```powershell
.\rilis\YunPloPrem\yunploprem-cli.exe "klip.mp4"
```

Hasilnya 480 fps dengan mode High, di folder `480fps` di samping klip. Klip asli tidak diubah. Pilihan yang sering dipakai:

| Pilihan | Guna |
|---|---|
| `--target 240` | fps hasil lain, 24 sampai 960 |
| `--mesin medium` | jauh lebih cepat daripada High |
| `--jenis amv` | ukuran hasil paling besar 60 MB |
| `--simpan slowmo` | frame yang sama sebagai 60 fps tanpa suara |
| `--suara tidak` | hasil tanpa suara |
| `--irama tidak` | gerakan anime dan jedanya dibiarkan seperti di v0.3.0 |
| `--start 10 --seconds 2` | hanya sebagian klip |

Klip di bawah 60 fps juga bisa (diuji dari 15 fps). AVI RGB, Ut Video, ProRes, dan format 4:2:2 atau 4:4:4 dibuka prosesor, lalu dirender di GPU seperti biasa. Kalau ada cut yang terlewat, tambahkan `--cut tinggi`.

Semua pilihan: `yunploprem-cli.exe --help`. Ukuran video sampai 4K, mendatar maupun tegak.

## Pasang di PC lain

Bagikan `rilis\YunPloPrem-0.5.1-setup.exe` (396 MB, buat dengan `.\build.ps1 setup`). Penerima cukup membukanya; tidak perlu hak admin atau unduhan tambahan.

- Perlu Windows 64-bit, kartu NVIDIA RTX, dan driver terbaru. Mode Kualitas dan Cepat perlu RTX 40 atau 50; RTX lain memakai RIFE. Baru diuji di satu PC: RTX 4050 Laptop, Windows 11.
- File setup tidak punya tanda tangan digital, jadi Windows menampilkan peringatan "penerbit tidak dikenal".
- Memasang versi baru mempertahankan pengaturan. Saat dicopot, pengaturan hanya dihapus kalau diizinkan.

## Bahasa

Ganti di Pengaturan, Tampilan, Bahasa. Teks Indonesia di kode adalah kuncinya; terjemahannya di `src/bahasa/<kode>.txt`, satu baris teks asli diikuti `= terjemahan`. Setelah menambah atau mengubah teks, jalankan `tests\uji_bahasa.py teks`: teks yang belum diterjemahkan atau tempat isiannya salah disebut satu per satu. Terjemahan dibuat dengan AI; perbaikan dari penutur asli diterima.

## Kompilasi

```powershell
.\build.ps1 all
.\build.ps1 rilis
.\build.ps1 setup
```

Perintah kedua membuat folder siap pakai `rilis\YunPloPrem` (711 MB). Folder itu boleh dipindah ke mana saja. Membuatnya lagi tidak menyentuh pengaturan dan antrean di dalamnya. Perintah ketiga juga membuat file setup, dengan Inno Setup 7.1.1 di `third_party\innosetup`.

Uji: `build\test_*.exe`, `tests\uji_cli.py`, `tests\uji_app.py`, `tests\uji_bahasa.py`, `tests\uji_rilis.py`, `tests\uji_setup.py`, dan `tests\uji_akhir.py`.

Repo ini tidak cukup untuk kompilasi di PC lain. Pustaka (TensorRT, CUDA runtime, FFmpeg, NVIDIA VFX SDK), model AI, dan klip uji tidak disertakan karena besar atau lisensinya belum pasti boleh dibagikan. Asal dan SHA-256 sebagian unduhan ada di `docs/unduhan.sha256`. Letak Visual Studio ditulis di `build.ps1`.

## Hasil ukur

Repo ini tidak memuat angka kecepatan pustaka NVIDIA, karena lisensinya melarang menerbitkannya tanpa izin. Jangan menambahkannya ke kode, dokumen, atau pesan commit. Catatan kerja yang memuat angka disimpan di folder `catatan`, yang tidak ikut ke repo.
