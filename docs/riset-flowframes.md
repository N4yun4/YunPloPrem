# Riset Flowframes

Diperiksa 31 Desember 2026, dari kode [n00mkrad/flowframes](https://github.com/n00mkrad/flowframes) cabang `main` dan Flowframes 1.36.0 di `E:\Flowframes`.

Kodenya berlisensi GPL-3.0. Yang dipelajari hanya cara kerjanya; tidak ada kode yang disalin ke YunPloPrem. Kesimpulan tentang versi terbaru berasal dari membaca kode, bukan menjalankannya.

## Alur kerjanya

Flowframes punya dua jalur:

| | Jalur lama (RIFE CUDA, NCNN) | Jalur baru (RIFE NCNN lewat VapourSynth) |
|---|---|---|
| Baca video | Semua frame diekstrak ke gambar | Langsung dari video |
| AI | Proses Python atau exe terpisah | Plugin VapourSynth |
| Hasil | Gambar, lalu di-encode per potongan | Dialirkan langsung ke encoder |
| Mesin AI | PyTorch atau Vulkan | Vulkan |

Log di PC-mu memakai jalur lama: PNG, RIFE 4.0, dan encode CPU. Versi terbaru sudah punya jalur tanpa gambar sementara, tetapi memakai Vulkan. Jadi keunggulan YunPloPrem tidak boleh hanya "tanpa PNG"; mesin AI-nya harus benar-benar lebih cepat.

## Yang ditiru idenya

| Ide | Penerapan di YunPloPrem |
|---|---|
| AI dijeda saat encoder tertinggal | Antrean terbatas antar bagian (PRD bagian 5) |
| Frame di seberang cut tidak dicampur; frame terakhir ditahan | F3. Nilai awal deteksi Flowframes 0,15–0,2 jadi titik awal penyetelan |
| Duplikat dicari pada gambar kecil, hanya kecerahan, dan tepi dipotong | F2. Murah dan tidak terganggu tepi video |
| Gerak dihitung setengah resolusi untuk video besar (bawaan mulai 1600 piksel) | Cadangan 4K |
| Matriks dan rentang warna dibaca dari video | F4 |
| Ukuran frame ditambal ke kelipatan yang diminta model lalu dipotong lagi | RIFE 4.25 dan 4.26 butuh kelipatan 64: 1080 → 1088 |

## Yang diperbaiki

**1. Duplikat dibuang, lalu dimasukkan lagi.**
Flowframes menginterpolasi antar frame unik, kemudian mengulang frame hasil sebanyak duplikat aslinya. Durasinya benar, tetapi gerakannya tidak sehalus fps yang tertulis. Simulasi untuk gerakan 30fps di file 60fps, target 480fps, per detik:

| Cara | Frame keluaran | Posisi gerak unik |
|---|---|---|
| Flowframes | 480 | 240 |
| YunPloPrem (F2) | 480 | 480 |

**2. Pembersih duplikat bisa mati untuk seluruh video.**
Di jalur baru, kalau video punya lebih dari 240 frame unik dan duplikatnya di bawah 15%, fitur ini dimatikan. Tersendat yang jarang akan tetap ada. YunPloPrem memeriksa tiap bagian video.

**3. Durasi hasil bisa kurang beberapa frame.**
Menyamakan durasi adalah pilihan yang harus dinyalakan. Di YunPloPrem durasi selalu sama.

**4. Tidak ada penjaga teks** di alur yang saya baca. Itu F7.

## Dampak ke PRD
- F2 ditegaskan: celah duplikat diisi gerakan baru, bukan pengulangan.
- Pembanding kecepatan tetap prototipe kita dan log Flowframes 1.36. Versi Flowframes terbaru belum diukur di PC-mu.
