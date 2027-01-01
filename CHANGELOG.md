# Riwayat versi

## v0.5.1 (1 Januari 2027)

- AVI tanpa kompresi (RGB) dari After Effects dan program lain bisa langsung dipakai. Begitu juga Ut Video, HuffYUV, MagicYUV, Lagarith, QuickTime Animation, PNG, ProRes, DNxHR, MJPEG, dan video 4:2:2, 4:4:4, atau lebih dari 10 bit. Klip seperti ini dibuka prosesor; perubahan warna dan rendernya tetap di GPU.
- Bagian transparan tidak ikut disimpan, dan hasilnya tetap 8 bit 4:2:0.
- AVI dan MOV tanpa kompresi yang besar cepat dibuka, karena daftar frame-nya dibaca dari daftar isi berkas.

## v0.5.0 (1 Januari 2027)

Aplikasi dan setup dalam 12 bahasa.

- Bahasa Indonesia, Inggris, Jepang, Mandarin (sederhana dan tradisional), Korea, Spanyol, Portugis (Brasil), Prancis, Jerman, Rusia, dan Vietnam. Jendela, pemberitahuan, dan pesan kesalahan ikut diterjemahkan.
- Pilih di Pengaturan, Tampilan, Bahasa; langsung berganti tanpa membuka ulang. Pemasangan baru memakai bahasa yang dipilih di setup; pengguna lama tetap melihat bahasa yang dipilih terakhir.
- Menekan Escape di daftar yang terbuka tidak lagi ikut menutup Pengaturan.
- Bantuan `yunploprem-cli.exe --help` masih dalam bahasa Indonesia.

## v0.4.1 (1 Januari 2027)

Perbaikan semua temuan audit v0.4.0.

- Peredam tangan berjalan di GPU, bersamaan dengan pembuatan frame berikutnya. Render lebih cepat, terutama 4K, dan gambarnya sama persis.
- Klip dengan piksel tidak persegi, misalnya 1440x1080 yang tampil 16:9, tidak lagi gepeng di hasil dan pratinjau.
- Warna klip BT.2020 SDR tidak lagi bergeser.
- Semua jalur suara ikut disimpan, lengkap dengan nama dan bahasanya. Sebelumnya hanya satu.
- RIFE menerima video tegak sampai 2160x3840.
- Jalur folder lebih dari 260 huruf bisa dipakai, dan pesan kesalahannya menyebut sebabnya.
- Klip yang diberikan ke jendela lewat baris perintah boleh memakai jalur relatif.
- Berkas lisensi NVIDIA di folder `lisensi` dilengkapi.
- Angka kecepatan NVIDIA dihapus dari repo.

## v0.4.0 (1 Januari 2027)

Gerakan lebih halus untuk anime dan Wuthering Waves.

- Gerakan diratakan: jeda sampai 0,17 detik di anime dan rekaman game yang tersendat diisi gerakan, tanpa frame diam sebelum cut. Pilihan "Frame kembar" menjadi Ratakan, Haluskan (cara v0.3.0), dan Biarkan; di perintah `--irama`.
- Tokoh anime yang digambar tiap beberapa frame saat kameranya bergeser ikut bergerak terus, dan lompatannya tidak lagi dikira cut.
- Tangan dan bentuk lain yang meloncat di celah lebar diredam (`--redam`).
- Satu folder video bisa dimasukkan sekaligus: "Pilih folder", ikon folder di antrean, atau Ctrl+Shift+O. Semua video barunya langsung terpilih.
- Klip yang banyak jedanya lebih lama dirender, karena jeda yang dulu diam sekarang diisi frame AI.
- File setup (`.\build.ps1 setup`): pemasangan tanpa hak admin, pintasan, pencopot, perjanjian pengguna, dan peringatan kalau kartu grafisnya tidak cocok.

## v0.3.0 (1 Januari 2027)

Versi pertama dengan jendela, dan folder siap pakai pertama.

- Jendela `YunPloPrem.exe` bergaya kaca: antrean, pengaturan per klip, jeda, lanjut, dan batal. Antrean kembali setelah aplikasi ditutup atau mati.
- Pratinjau: asli dan hasil dibandingkan dengan garis geser di waktu yang sama, laju 1x sampai 1/16, dan maju satu frame hasil.
- "Uji 1 detik" (tombol U): satu detik dari posisi putar dirender ke berkas sementara lalu diputar, tanpa mengubah antrean.
- Pita frame di hasil uji: isi tiap frame hasil, dan bagian klip asli yang tersendat.
- Potong awal dan akhir klip, preset, pilih beberapa klip, gandakan, urutkan, ulangi yang gagal, dan hapus yang selesai.
- Selama render: frame yang baru jadi, kemajuan seluruh antrean, beban GPU, suhu, dan VRAM. Kemajuan juga tampil di taskbar.
- Halaman Pengaturan: bawaan klip baru, tindakan setelah selesai, jeda saat disk hampir habis, pemberitahuan, bunyi, ukuran tampilan, pintasan, dan keterangan versi.
- Folder siap pakai `rilis\YunPloPrem`: bisa dipindah, tanpa Python, dan tanpa pemasangan.
- Hasil bisa disimpan tanpa suara (`--suara tidak`).
- Ikon aplikasi, letak jendela yang diingat, dan catatan render.
- Fps hasil bisa digeser dari 120 sampai 960 per 60, atau diketik dari 24 sampai 960.
- Program baris perintah berganti nama menjadi `yunploprem-cli.exe`.
- Perbaikan: garis banding bisa meleset sampai satu frame klip kalau potongannya tidak mulai tepat di sebuah frame.
- Perbaikan: memutar asli dan hasil bersamaan di 1x bisa 10-20% lebih lambat daripada seharusnya saat PC sibuk.
- Perbaikan: folder program yang tidak bisa ditulisi membuat semua render gagal, dan pratinjau mati kalau gambar kecil tidak bisa disimpan.
- Perbaikan: suara potongan klip bisa 17 ms lebih panjang daripada gambarnya.

## v0.2.0 (1 Januari 2027)

Versi pertama yang bisa dijalankan: `yunploprem.exe`.

- Program baris perintah: baca, AI, dan simpan berjalan bersamaan. Ctrl+C membatalkan tanpa meninggalkan berkas.
- RIFE untuk lima ukuran, dari 1280x720 sampai 3840x2160. VFG juga menerima 4K tegak.
- Kalau VRAM habis, render diulang dengan mesin yang lebih hemat, dan program memberi tahu.
- Peringatan kalau VRAM bebas kurang, dan pemeriksaan ruang disk sebelum mulai.
- Perbaikan: batas ukuran bisa terlewati sedikit di klip pendek yang ramai.
- Perbaikan: tepi gelap pada hasil RIFE untuk video yang ukurannya ditambal.

## v0.1.0 (1 Januari 2027)

Versi pertama di repo. Nama proyek berubah dari FrameLaju menjadi YunPloPrem.

- Baca H.264, HEVC, dan AV1 di GPU, termasuk 10 bit dan VFR.
- Deteksi cut, flash, dan frame ganda; urutan frame untuk 240-960 fps.
- Mesin AI NVIDIA VFG High sebagai bawaan, VFG Medium sebagai pilihan cepat, RIFE 4.22 lite sebagai cadangan.
- Simpan H.264, HEVC, atau AV1 beserta suara asli, versi slow-mo, dan batas ukuran berkas.

Belum ada program yang bisa dijalankan.
