# Kompilasi: .\build.ps1 [app|jendela|test|all|rilis|setup]. Hasil di build\. app = YunPloPrem.exe dan yunploprem-cli.exe, jendela = YunPloPrem.exe dan yang memakai pemeriksa memori, test = semua program uji.
# rilis = app, lalu folder siap pakai rilis\YunPloPrem. Pengaturan dan mesin yang sudah dibangun di folder itu tidak disentuh.
# setup = rilis, lalu file setup rilis\YunPloPrem-<versi>-setup.exe.
param([ValidateSet('app', 'jendela', 'test', 'all', 'rilis', 'setup')][string]$Target = 'all', [string]$Only = '')
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$vc = 'D:\KasirBangunan-alat\vs\VC\Auxiliary\Build\vcvars64.bat'
$trt = 'third_party\tensorrt-rtx\TensorRT-RTX-1.7.1.116'
$cudart = 'third_party\cudart\cuda_cudart-windows-x86_64-13.4.92-archive'
$ff = (Get-Item 'third_party\ffmpeg\*').FullName
$crt = 'third_party\cudacrt\cuda_crt-windows-x86_64-13.4.92-archive'
New-Item -ItemType Directory -Force build | Out-Null

$flags = "/nologo /MP /FS /std:c++20 /O2 /EHsc /W4 /utf-8 /MD /DUNICODE /D_UNICODE /DNOMINMAX /external:W0 /external:I $trt\include /external:I $cudart\include /external:I $crt\include /external:I $ff\include /external:I third_party\vfx-sdk\include"
$libs = "/link /LIBPATH:$trt\lib /LIBPATH:$cudart\lib\x64 tensorrt_rtx_1_7.lib tensorrt_onnxparser_rtx_1_7.lib cudart.lib"
$ffLibs = "/LIBPATH:$ff\lib avformat.lib avcodec.lib avutil.lib swresample.lib"
foreach ($kernel in 'soften', 'to420') {
    $made = (Get-FileHash -Algorithm SHA256 -InputStream ([IO.MemoryStream]::new([Text.Encoding]::UTF8.GetBytes([IO.File]::ReadAllText("$PSScriptRoot\src\$kernel.cu").Replace("`r`n", "`n"))))).Hash
    if ((Get-Content "src\${kernel}_ptx.h" -Raw) -notmatch $made) { Write-Host "src\$kernel.cu berubah. Jalankan dulu: python tools\buat_kernel.py"; exit 1 }
}
$jobs = @()
$engine = 'src\rife_engine.cpp src\color_nets.cpp src\trt_net.cpp'
# Jendela tidak memuat pustaka NVIDIA maupun FFmpeg; semua itu ada di yunploprem-cli.exe.
$imgui = 'third_party\imgui\imgui.cpp third_party\imgui\imgui_draw.cpp third_party\imgui\imgui_tables.cpp third_party\imgui\imgui_widgets.cpp third_party\imgui\backends\imgui_impl_dx11.cpp third_party\imgui\backends\imgui_impl_win32.cpp'
$window = "/external:I third_party\imgui /DIMGUI_USE_WCHAR32 /DIMGUI_DEFINE_MATH_OPERATORS /DIMGUI_DISABLE_DEMO_WINDOWS /DIMGUI_DISABLE_DEBUG_TOOLS src\app.cpp src\ui.cpp src\ui_preview.cpp src\ui_pages.cpp src\viewer.cpp src\player.cpp src\picture.cpp src\prefs.cpp src\bahasa.cpp src\queue.cpp src\worker.cpp $imgui build\app.res /link /SUBSYSTEM:WINDOWS d3d11.lib dxgi.lib d3dcompiler.lib user32.lib gdi32.lib shell32.lib ole32.lib dwmapi.lib shlwapi.lib advapi32.lib powrprof.lib"
$app = "src\main.cpp src\serve.cpp src\pipeline.cpp src\soften.cpp src\nvml.cpp src\timeline.cpp src\video_in.cpp src\video_out.cpp src\engine.cpp src\vfg_engine.cpp $engine $libs $ffLibs"
$debug = $flags -replace '/O2', '/Od /Zi /RTC1' -replace '/MD ', '/MDd '
if ($Target -in 'app', 'all', 'rilis', 'setup') { $jobs += "cl $flags /Fobuild\app\ /Febuild\yunploprem-cli.exe $app" }
if ($Target -ne 'test') {
    $jobs += "cl $flags /Fobuild\jendela\ /Febuild\YunPloPrem.exe $window"
}
if ($Target -in 'jendela', 'test', 'all') { $jobs += "cl $debug /Fdbuild\jendela-periksa\ /Fobuild\jendela-periksa\ /Febuild\YunPloPrem_periksa.exe $window" }
if ($Target -in 'test', 'all') {
    # Program yang sama dengan pemeriksa memori Microsoft; kebocoran dilaporkan saat keluar.
    $jobs += "cl $debug /Fdbuild\app-periksa\ /Fobuild\app-periksa\ /Febuild\yunploprem-cli_periksa.exe $app"
    $jobs += "cl $debug /Fdbuild\video-periksa\ /Fobuild\video-periksa\ /Febuild\test_video_periksa.exe tests\test_video.cpp src\video_in.cpp $libs $ffLibs"
    $jobs += "cl $flags /Fobuild\test\ /Febuild\test_engine.exe tests\test_engine.cpp $engine $libs"
    $jobs += "cl $flags /Fobuild\vfg-uji\ /Febuild\test_vfg.exe tests\test_vfg.cpp src\engine.cpp src\vfg_engine.cpp $engine $libs"
    $jobs += "cl $flags /Fobuild\warna\ /Febuild\test_color.exe tests\test_color.cpp src\color_nets.cpp src\trt_net.cpp src\video_in.cpp $libs $ffLibs"
    $jobs += "cl $debug /Fdbuild\waktu\ /Fobuild\waktu\ /Febuild\test_timeline.exe tests\test_timeline.cpp src\timeline.cpp $libs"
    # Uji yang sama dengan pengoptimalan: kesalahan bisa muncul hanya di salah satunya.
    $jobs += "cl $flags /Fobuild\waktu2\ /Febuild\test_timeline_cepat.exe tests\test_timeline.cpp src\timeline.cpp $libs"
    $jobs += "cl $debug /Fdbuild\redam\ /Fobuild\redam\ /Febuild\test_soften.exe tests\test_soften.cpp src\soften.cpp $libs"
    $jobs += "cl $flags /Fobuild\redam2\ /Febuild\test_soften_cepat.exe tests\test_soften.cpp src\soften.cpp $libs"
    $jobs += "cl $flags /Fobuild\cut\ /Febuild\test_cut.exe tests\test_cut.cpp src\timeline.cpp src\video_in.cpp $engine $libs $ffLibs"
    $jobs += "cl $flags /Fobuild\video\ /Febuild\test_video.exe tests\test_video.cpp src\video_in.cpp $libs $ffLibs"
    $jobs += "cl $flags /Fobuild\palsu\ /Febuild\pekerja_palsu.exe tests\pekerja_palsu.cpp"
    $jobs += "cl $debug /Fdbuild\antrean\ /Fobuild\antrean\ /Febuild\test_queue.exe tests\test_queue.cpp src\queue.cpp src\worker.cpp $libs shell32.lib shlwapi.lib"
    $jobs += "cl $flags /Fobuild\antrean2\ /Febuild\test_queue_cepat.exe tests\test_queue.cpp src\queue.cpp src\worker.cpp $libs shell32.lib shlwapi.lib"
    $jobs += "cl $flags /Fobuild\pratinjau\ /Febuild\test_player.exe tests\test_player.cpp src\player.cpp src\worker.cpp src\picture.cpp src\video_in.cpp $libs $ffLibs d3d11.lib d3dcompiler.lib"
    $jobs += "cl $flags /Fobuild\simpan\ /Febuild\test_simpan.exe tests\test_simpan.cpp src\video_out.cpp src\video_in.cpp $libs $ffLibs"
}
New-Item -ItemType Directory -Force build\test, build\warna, build\video, build\waktu, build\waktu2, build\cut, build\redam, build\redam2, build\vfg-uji, build\simpan, build\vfg, build\app, build\app-periksa, build\video-periksa, build\palsu, build\antrean, build\antrean2, build\pratinjau, build\jendela, build\jendela-periksa | Out-Null
if ($Only) { $jobs = @($jobs | Where-Object { $_ -match "/Febuild\\($Only)\.exe" }) }  # misalnya -Only 'YunPloPrem|test_player'
# Semua program dikompilasi bersamaan; foldernya masing-masing, jadi tidak saling mengganggu.
cmd /c "`"$vc`" >nul 2>nul && set" | ForEach-Object { if ($_ -match '^([^=]+)=(.*)$') { Set-Item -LiteralPath "env:$($Matches[1])" $Matches[2] } }
if ($jobs -match 'app\.res') {  # ikon dan versi
    rc.exe /nologo /fo build\app.res src\app.rc
    if ($LASTEXITCODE) { Write-Host 'KOMPILASI GAGAL'; exit 1 }
}
$running = foreach ($i in 0..($jobs.Count - 1)) {
    $p = Start-Process cl.exe $jobs[$i].Substring(3) -NoNewWindow -PassThru -RedirectStandardOutput "build\log_$i.txt" -RedirectStandardError "build\log_${i}_e.txt"
    $null = $p.Handle  # tanpa ini ExitCode kosong
    $p
}
$running | Wait-Process
$failed = $false
foreach ($i in 0..($jobs.Count - 1)) {
    $text = Get-Content "build\log_$i.txt" | Where-Object { $_ -match 'error|warning|note:' }
    if ($text) { $text }
    if ($running[$i].ExitCode) { $failed = $true }
}
if ($failed) { Write-Host 'KOMPILASI GAGAL'; exit 1 }

# DLL ditaut keras supaya tidak memakan tempat dua kali.
foreach ($dll in "$trt\bin\tensorrt_rtx_1_7.dll", "$trt\bin\tensorrt_onnxparser_rtx_1_7.dll",
    "$ff\bin\avformat-63.dll", "$ff\bin\avcodec-63.dll", "$ff\bin\avutil-61.dll", "$ff\bin\swresample-7.dll") {
    $to = Join-Path build (Split-Path $dll -Leaf)
    if (-not (Test-Path $to)) { New-Item -ItemType HardLink -Path $to -Target (Resolve-Path $dll).Path | Out-Null }
}
# Hanya empat DLL ini yang diperlukan VFG. Foldernya terpisah karena memakai versi CUDA runtime lain.
foreach ($dll in 'cudart64_12.dll', 'NVCVImage.dll', 'NVVideoEffects.dll', 'nvVFXVideoFrameGeneration.dll') {
    $to = Join-Path 'build\vfg' $dll
    if (-not (Test-Path $to)) { New-Item -ItemType HardLink -Path $to -Target (Resolve-Path "third_party\nvidia-vfx\nvvfx\libs\$dll").Path | Out-Null }
}
Write-Host 'KOMPILASI BERHASIL'

if ($Target -in 'rilis', 'setup') {
    $to = Join-Path $PSScriptRoot 'rilis\YunPloPrem'
    New-Item -ItemType Directory -Force "$to\vfg", "$to\models\onnx-campur-garis", "$to\lisensi" | Out-Null
    foreach ($exe in "$to\YunPloPrem.exe", "$to\yunploprem-cli.exe") {  # diperiksa dulu, supaya folder tidak tertinggal setengah baru
        if (Test-Path $exe) { try { [IO.File]::Open($exe, 'Open', 'ReadWrite', 'None').Close() } catch { Write-Host "GAGAL: $exe sedang dipakai. Tutup YunPloPrem dulu."; exit 1 } }
    }
    $redist = (Get-Item 'D:\KasirBangunan-alat\vs\VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT')[-1].FullName
    Copy-Item build\YunPloPrem.exe, build\yunploprem-cli.exe, docs\BACA-DULU.txt, docs\READ-ME-FIRST.txt, "$trt\bin\tensorrt_rtx_1_7.dll", "$trt\bin\tensorrt_onnxparser_rtx_1_7.dll",
        "$ff\bin\avformat-63.dll", "$ff\bin\avcodec-63.dll", "$ff\bin\avutil-61.dll", "$ff\bin\swresample-7.dll",
        "$redist\msvcp140.dll", "$redist\msvcp140_atomic_wait.dll", "$redist\vcruntime140.dll", "$redist\vcruntime140_1.dll" $to -Force
    Copy-Item build\vfg\*.dll "$to\vfg" -Force
    Copy-Item models\onnx-campur-garis\4.22.lite_*.onnx "$to\models\onnx-campur-garis" -Force
    $nv = 'third_party\nvidia-vfx\nvidia_vfx-0.2.1.0.dist-info\licenses\packaging'
    $licenses = @{ 'FFmpeg.txt' = "$ff\LICENSE.txt"; 'FFmpeg, kode sumber.txt' = 'setup\SUMBER-FFMPEG.txt'; 'GPL-3.txt' = 'setup\GPL-3.txt'; 'Perjanjian pengguna.txt' = 'setup\PERJANJIAN.txt'; 'User agreement.txt' = 'setup\PERJANJIAN.en.txt'; 'CUDA runtime.txt' = "$cudart\LICENSE"; 'Dear ImGui.txt' = 'third_party\imgui\LICENSE.txt'; 'RIFE (vs-rife).txt' = 'third_party\vsrife\LICENSE'
        'TensorRT for RTX, pihak ketiga.txt' = "$trt\doc\Acknowledgements.txt"; 'NVIDIA VFX SDK.pdf' = "$nv\NVIDIA-Software-License-Agreement-2025.05.05.pdf"; 'NVIDIA VFX SDK, model.pdf' = "$nv\NVIDIA-Open-Model-License-Agreements-24-10-2025.pdf"; 'NVIDIA VFX SDK, ketentuan produk AI.pdf' = "$nv\product-specific-terms-for-nvidia-ai-products-2025.05.05.pdf"; 'Notice.txt' = 'setup\Notice.txt'; 'TensorRT for RTX, perjanjian.txt' = 'setup\TENSORRT-RTX.txt'; 'NVIDIA VFX SDK, pihak ketiga.txt' = "$nv\ThirdPartyLicenses_VFX_SDK.txt" }
    Remove-Item "$to\lisensi\TensorRT for RTX.txt" -ErrorAction SilentlyContinue  # nama lama di v0.4.0
    foreach ($name in $licenses.Keys) { Copy-Item $licenses[$name] "$to\lisensi\$name" -Force }
    Write-Host ("FOLDER SIAP PAKAI: {0} ({1:N0} MB)" -f $to, ((Get-ChildItem $to -Recurse -File | Where-Object FullName -notmatch '\\(pengaturan|models\\cache)\\' | Measure-Object Length -Sum).Sum / 1e6))
}

if ($Target -eq 'setup') {
    $version = [regex]::Match((Get-Content src\version.h -Raw), 'APP_VERSION "([^"]+)"').Groups[1].Value
    & third_party\innosetup\ISCC.exe /Qp "/DVersi=$version" setup\yunploprem.iss
    if ($LASTEXITCODE) { Write-Host 'FILE SETUP GAGAL DIBUAT'; exit 1 }
    $file = Get-Item "rilis\YunPloPrem-$version-setup.exe"
    Write-Host ("FILE SETUP: {0} ({1:N0} MB)" -f $file.FullName, ($file.Length / 1e6))
}
