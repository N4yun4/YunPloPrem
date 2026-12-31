# Riset fitur aplikasi: jendela utama dan Pengaturan

Diperiksa 1 Januari 2027. Yang dipelajari hanya fitur dan susunannya. Tidak ada kode dari Flowframes (GPL-3.0), REAL Video Enhancer, atau TheAnimeScripter (AGPL-3.0) yang disalin.

## Yang diperiksa

| Sumber | Yang dipakai |
|---|---|
| [Pedoman Pengaturan Windows](https://learn.microsoft.com/en-us/windows/apps/design/app-settings/guidelines-for-app-settings) | Pilihan sesedikit mungkin dengan bawaan yang masuk akal, langsung berlaku, satu pintu masuk, memenuhi jendela, versi dan lisensi di bagian Tentang. Perintah yang sering dipakai tidak ditaruh di Pengaturan |
| [Flowframes](https://github.com/n00mkrad/flowframes) dan [riwayat versinya](https://github.com/n00mkrad/flowframes/blob/main/changelog.txt) | Antrean, pilihan fps, potongan klip, suara, catatan render |
| [REAL Video Enhancer](https://github.com/TNTwise/REAL-Video-Enhancer) | Frame terbaru tampil selama render |
| [Jendela](https://docs.topazlabs.com/video-ai/features/user-interface) dan [Preferences Topaz Video](https://docs.topazlabs.com/topaz-video/reference-guide/preferences) | Preset, tombol putar dan titik potong di bawah gambar, garis geser antara asli dan hasil, bawaan untuk klip baru |
| [Preferences Adobe Media Encoder](https://helpx.adobe.com/media-encoder/desktop/encoding-quick-start-and-basics/preferences.html) | Nama hasil tidak menimpa yang lama, pilihan antrean |
| [Preferences HandBrake](https://handbrake.fr/docs/en/1.9.0/technical/preferences.html) | Tindakan setelah selesai, jeda saat ruang disk hampir habis |
| [TheAnimeScripter](https://github.com/NevermindNilas/TheAnimeScripter) | Pembanding daftar fitur |

## Jendela utama

| Fitur | Perbaikan dibanding yang sudah ada |
|---|---|
| Garis geser asli dan hasil | Keduanya selalu di waktu yang sama. Panah memindah satu frame hasil, jadi frame buatan bisa diperiksa satu per satu |
| Potong awal dan akhir | Ditarik di garis waktu, atau tombol I dan O. Perkiraan waktu dan ukuran ikut berubah |
| Gambar selama render | Frame yang baru jadi tampil dua kali per detik, langsung dari mesin render tanpa berkas sementara |
| Preset | Menyimpan semua pilihan sekaligus dengan nama sendiri |
| Pilih beberapa klip | Mengubah satu pilihan hanya mengubah pilihan itu; yang lain tetap berbeda per klip |
| Antrean | Gandakan, render berikutnya, urutkan, ulangi yang gagal, hapus yang selesai |
| Kemajuan seluruh antrean | Dihitung dari lama klip, ukuran, dan mode, bukan jumlah klip |
| Keadaan GPU | Beban, suhu, dan VRAM, hanya selama render supaya GPU bisa tidur saat aplikasi diam |

## Pengaturan

| Bagian | Isi |
|---|---|
| Klip baru | Jenis, fps, mode, kecepatan asli atau slow-mo, format, suara, folder hasil |
| Render | Mulai otomatis, tindakan setelah selesai, jeda saat disk hampir habis, pemberitahuan, bunyi, bersihkan antrean |
| Tampilan | Ukuran 90-150%, latar, animasi, putar berulang |
| Pintasan | Semua tombol keyboard |
| Tentang | Versi, GPU dan driver, salin keterangan, catatan render, folder pengaturan, kembalikan ke bawaan |

Tanpa pilihan, karena hampir semua orang menginginkannya: letak jendela diingat, kemajuan tampil di taskbar, dan setiap render dicatat di `pengaturan/catatan.txt`.

Tindakan setelah selesai (tutup, tidur, matikan PC) tidak disimpan. Pilihan lama yang terlupa bisa mematikan PC di hari lain. Hitungan mundur 30 detik bisa dibatalkan, dan render yang dibatalkan pengguna tidak menjalankannya.

## Yang tidak dibuat

| Fitur | Alasan |
|---|---|
| Pilih GPU, memori, jumlah thread | Program memilih sendiri menurut VRAM bebas |
| Folder sementara | Tidak ada berkas gambar sementara |
| Pembaruan otomatis | Repo masih privat |
| Bahasa dan tema terang | Satu pengguna, dan latarnya mengikuti gambar klip |
| Suara saat pratinjau | Pratinjau dipakai pada laju 1/8; ditinjau lagi kalau diperlukan |
| Crop dan upscale | Bukan tujuan aplikasi ini |
| Pengiriman data pemakaian | Tidak ada data yang keluar dari PC |
