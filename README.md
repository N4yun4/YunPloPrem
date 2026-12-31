# YunPloPrem

Aplikasi Windows untuk membuat video 60 fps menjadi 240-960 fps dengan AI, terutama untuk AMV. C++20, berjalan di GPU NVIDIA RTX.

**Status: v0.1.0, belum bisa dipakai.** Bagian mesinnya sudah jadi dan teruji satu per satu, tetapi programnya (`yunploprem.exe`) baru dirangkai di Tugas 5.

| Bagian | Berkas | Status |
|---|---|---|
| Baca video di GPU | `src/video_in.*` | selesai |
| Deteksi cut, frame ganda, dan urutan frame | `src/timeline.*` | selesai |
| Mesin AI: VFG High (bawaan), VFG Medium, RIFE | `src/engine.*`, `src/vfg_engine.*`, `src/rife_engine.*` | selesai |
| Simpan video, suara, dan batas ukuran | `src/video_out.*` | selesai |
| Program baris perintah | | berikutnya |
| Tampilan | | sesudah itu |

- Riwayat versi: [CHANGELOG.md](CHANGELOG.md)

## Kompilasi

```powershell
.\build.ps1 test
```

Repo ini tidak cukup untuk kompilasi di PC lain. Pustaka (TensorRT, CUDA runtime, FFmpeg, NVIDIA VFX SDK), model AI, dan klip uji tidak disertakan karena besar atau lisensinya belum pasti boleh dibagikan. Asal dan SHA-256 sebagian unduhan ada di `docs/unduhan.sha256`. Letak Visual Studio ditulis di `build.ps1`.
