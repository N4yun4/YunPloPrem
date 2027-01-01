# Audit YunPloPrem v0.4.0

1 Januari 2027. Kode inti, antrean, jendela, setup, lisensi, dan repo dibaca; kecurigaan lalu dicoba di RTX 4050 Laptop. Kode program tidak diubah. Rangkaian uji v0.4.0 tidak diulang: semuanya lulus sebelum rilis dan kodenya sama.

## Keadaan sekarang

Temuan 2 sampai 10 diperbaiki di v0.4.1, masing-masing dengan uji. Untuk temuan 1, pembuatnya memilih repo tetap terbuka. Angka ukur dihapus dari semua berkas, dan dokumen yang memuatnya dipindah ke luar repo.

Bagian di bawah ini adalah keadaan v0.4.0 saat diaudit.

## Penilaian

Angka ini penilaianku, bukan hasil ukur.

| Bagian | Nilai | Alasan |
|---|---|---|
| Keandalan | 9/10 | 96 berkas yang sengaja dirusak: tidak ada yang membuatnya mati mendadak atau macet |
| Keamanan program | 9/10 | tidak ada kode jaringan; berkas daftar putar yang menyamar jadi video ditolak tanpa menghubungi server |
| Kecepatan dan memori | 8/10 | klip 10 menit: RAM rata sampai akhir. Peredam masih berat di 4K |
| Mutu gambar | 7/10 | bagus di klip biasa; tangan cepat masih sedikit meleleh; rasio piksel dan BT.2020 salah |
| Kemudahan dipakai | 8/10 | 1.000 klip sekaligus tetap ringan; beberapa pesan kesalahan kurang tepat |
| Kode dan uji | 8/10 | rapi, banyak uji otomatis; kompilasi hanya bisa di PC ini |
| Siap untuk umum | 4/10 | lihat temuan 1 dan 2; baru diuji di satu PC |

## Temuan

### Mendesak

**1. Repo terbuka untuk umum, padahal dokumennya memuat hasil ukur NVIDIA.** GitHub mencatat repo dibuka pada 31 Desember 2026, 18:49 UTC. Lisensi VFX SDK (8.9) dan TensorRT for RTX (2.13) melarang membagikan hasil ukur tanpa izin tertulis. Angkanya ada di PRD, `docs/`, beberapa berkas `src/`, `tests/`, dan `tools/`, juga di riwayat commit sejak v0.1.0. Alamat email pembuat commit dan nama folder di PC ini ikut terlihat.
Statistik GitHub saat diperiksa: 9 kunjungan dari 1 pengunjung, 0 salinan (clone), 0 unduhan setup. Statistik ini bisa terlambat.
Perbaikan: jadikan privat dulu. Kalau nanti mau dibuka, bersihkan angka dan riwayatnya lebih dulu.

### Penting

**2. Berkas lisensi di setup belum lengkap.** Lisensi model NVIDIA (3.1) meminta berkas "Notice" berisi kalimat atribusi; berkas itu tidak ada. Teks perjanjian TensorRT for RTX dan ketentuan khusus produk AI NVIDIA juga tidak ikut, hanya daftar pihak ketiganya. Menurut bacaanku, kedua lisensi mengizinkan pustakanya dibagikan di dalam aplikasi dengan syarat. Ini bukan nasihat hukum.

**3. Klip dengan piksel tidak persegi menjadi gepeng.** Klip 1440x1080 yang seharusnya tampil 16:9 keluar sebagai 4:3, tanpa peringatan. Mengenai sebagian rekaman TV, DVD, dan kamera lama. Klip game dan anime dari internet umumnya tidak kena.

### Sedang

**4. Warna klip BT.2020 SDR bergeser.** Merah [188, 31, 30] menjadi [196, 40, 30]; hijau [29, 157, 60] menjadi [22, 151, 60]. Klip BT.709 tepat sama. Jarang ditemui.

**5. Hanya satu jalur suara yang disimpan, tanpa pemberitahuan.** Rekaman OBS dengan suara game dan mikrofon terpisah kehilangan salah satunya.

**6. Video tegak 1440x2560 gagal dengan RIFE.** Dengan Cepat berhasil. Mengenai pemilik kartu RTX 20 dan 30, yang hanya bisa memakai RIFE. Pesannya jelas.

**7. Peredam tangan memperlambat 4K.** Framenya disalin lewat RAM dan CPU. Memindahkannya ke GPU adalah perbaikan kecepatan terbesar yang tersisa.

### Kecil

**8. Jalur folder lebih dari 260 huruf gagal** dengan pesan "Folder hasil tidak bisa dibuat", yang tidak menyebut sebabnya.

**9. Klip yang diberikan lewat baris perintah dengan jalur relatif gagal dirender** ("Berkas tidak ditemukan"). Seret dan tombol Pilih klip tidak kena.

**10. Peringatan analisis kode: 8, semuanya ringan.** Satu layak dirapikan: `main.cpp:346` memakai penanda selesai yang bisa kosong kalau Windows gagal membuatnya.

## Yang sudah baik

- Batal, disk penuh, memori GPU habis, dan mesin mati mendadak sudah ditangani; berkas setengah jadi tidak pernah memakai nama hasil akhir.
- Antrean yang rusak disisihkan, bukan dihapus, dan aplikasi tetap terbuka.
- Klip 10 menit: 18.000 frame menjadi tepat 36.000, panjang suara dan gambar sama-sama 600 detik.
- Tidak ada kata sandi, kunci, model, atau klip di repo maupun riwayatnya.

## Yang belum diperiksa

PC lain, kartu selain RTX 4050, Windows 10, render berjam-jam, dan klip HDR di layar HDR.

## Urutan yang disarankan

1. Jadikan repo privat (temuan 1).
2. v0.4.1: temuan 2, 3, 4, 5, 8, 9, dan 10, masing-masing dengan uji baru.
3. v0.5.0: peredam di GPU (7) dan RIFE tegak (6).
4. Coba di satu PC lain sebelum dibagikan lebih luas.
