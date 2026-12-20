# CapkfaPlus - Dependency Setup Script
# Chay script nay de tai va giai nen tat ca dependencies can thiet
# Yeu cau: PowerShell 5.1+, Internet connection

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot

Write-Host "============================================" -ForegroundColor Cyan
Write-Host "  CapkfaPlus - Dependency Setup" -ForegroundColor Cyan
Write-Host "============================================" -ForegroundColor Cyan
Write-Host ""

$downloadDir = "$root\.deps-download"
New-Item -ItemType Directory -Force -Path $downloadDir | Out-Null

function Download-And-Extract {
    param([string]$Name, [string]$Url, [string]$OutDir, [string]$ArchiveName)

    if (Test-Path $OutDir) {
        Write-Host "[SKIP] $Name - da co" -ForegroundColor Yellow
        return
    }

    $archive = "$downloadDir\$ArchiveName"
    if (!(Test-Path $archive)) {
        Write-Host "[DOWN] $Name ..." -ForegroundColor Green
        try {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            $wc = New-Object System.Net.WebClient
            $wc.DownloadFile($Url, $archive)
        } catch {
            Write-Host "[FAIL] Khong tai duoc $Name : $_" -ForegroundColor Red
            Write-Host "       Hay tai thu cong: $Url" -ForegroundColor Red
            Write-Host "       Giai nen vao: $OutDir" -ForegroundColor Red
            return
        }
    }

    Write-Host "[EXTRACT] $Name ..." -ForegroundColor Green
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

    if ($ArchiveName -match "\.zip$") {
        Expand-Archive -Path $archive -DestinationPath $OutDir -Force
    } elseif ($ArchiveName -match "\.tar\.gz$") {
        tar -xzf $archive -C $OutDir
    }
    Write-Host "[OK] $Name" -ForegroundColor Green
}

# ==== Medius C API SDK ====
Write-Host ""
Write-Host "--- Medius C API SDK ---" -ForegroundColor Magenta
$mediusDir = "$root\deps\medius\lib"
if (!(Test-Path "$mediusDir\medius_capi.dll")) {
    $mediusUrl = "https://github.com/nicll/medius/releases/download/v3.5.1/medius-capi-x86_64-pc-windows-msvc.tar.gz"
    $mediusArchive = "$downloadDir\medius-capi.tar.gz"
    $mediusTmp = "$downloadDir\medius-tmp"

    if (!(Test-Path $mediusArchive)) {
        Write-Host "[DOWN] Medius SDK v3.5.1 ..." -ForegroundColor Green
        try {
            [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
            $wc = New-Object System.Net.WebClient
            $wc.DownloadFile($mediusUrl, $mediusArchive)
        } catch {
            Write-Host "[FAIL] Khong tai duoc Medius SDK" -ForegroundColor Red
            Write-Host "       Tai thu cong: $mediusUrl" -ForegroundColor Red
        }
    }

    if (Test-Path $mediusArchive) {
        New-Item -ItemType Directory -Force -Path $mediusTmp | Out-Null
        tar -xzf $mediusArchive -C $mediusTmp

        New-Item -ItemType Directory -Force -Path "$root\deps\medius\include" | Out-Null
        New-Item -ItemType Directory -Force -Path "$root\deps\medius\lib" | Out-Null

        $extracted = Get-ChildItem $mediusTmp -Recurse -Filter "medius.h" | Select-Object -First 1
        if ($extracted) { Copy-Item $extracted.FullName "$root\deps\medius\include\medius.h" -Force }

        Get-ChildItem $mediusTmp -Recurse -Filter "medius_capi.dll" | Select-Object -First 1 | ForEach-Object { Copy-Item $_.FullName "$root\deps\medius\lib\" -Force }
        Get-ChildItem $mediusTmp -Recurse -Filter "medius_capi.dll.lib" | Select-Object -First 1 | ForEach-Object { Copy-Item $_.FullName "$root\deps\medius\lib\" -Force }
        Get-ChildItem $mediusTmp -Recurse -Filter "medius_capi.lib" | Select-Object -First 1 | ForEach-Object { Copy-Item $_.FullName "$root\deps\medius\lib\" -Force }

        Write-Host "[OK] Medius SDK" -ForegroundColor Green
    }
} else {
    Write-Host "[SKIP] Medius SDK - da co" -ForegroundColor Yellow
}

# ==== Manual downloads (too large for auto-download or require login) ====
Write-Host ""
Write-Host "--- Cac dependency can tai thu cong ---" -ForegroundColor Magenta
Write-Host ""

$manual = @(
    @{
        Name = "NVIDIA CUDA Toolkit 12.x"
        Check = "nvcc --version"
        Url = "https://developer.nvidia.com/cuda-downloads"
        Dir = "CUDA (system install)"
    },
    @{
        Name = "TensorRT 10.x"
        Check = "$root\library\TensorRT\include\NvInfer.h"
        Url = "https://developer.nvidia.com/tensorrt"
        Dir = "library\TensorRT\"
    },
    @{
        Name = "cuDNN v9.12"
        Check = "$root\library\CUDNN\bin"
        Url = "https://developer.nvidia.com/cudnn-downloads"
        Dir = "library\CUDNN\"
    },
    @{
        Name = "ONNX Runtime"
        Check = "$root\library\ONNX\include\onnxruntime_cxx_api.h"
        Url = "https://github.com/microsoft/onnxruntime/releases"
        Dir = "library\ONNX\"
    },
    @{
        Name = "OpenVINO 2024.x"
        Check = "$root\library\openvino\runtime"
        Url = "https://docs.openvino.ai/2024/get-started/install-openvino.html"
        Dir = "library\openvino\"
    },
    @{
        Name = "NDI SDK 6"
        Check = "$root\library\NDI\Include\Processing.NDI.Lib.h"
        Url = "https://ndi.video/for-developers/ndi-sdk/"
        Dir = "library\NDI\"
    },
    @{
        Name = "Intel TBB"
        Check = "$root\library\TBB\bin"
        Url = "https://github.com/oneapi-src/oneTBB/releases"
        Dir = "library\TBB\"
    }
)

$missing = @()
foreach ($dep in $manual) {
    $found = $false
    if ($dep.Check -match "\\") {
        $found = Test-Path $dep.Check
    } else {
        try { & cmd /c $dep.Check 2>&1 | Out-Null; $found = $true } catch {}
    }

    if ($found) {
        Write-Host "[OK]   $($dep.Name)" -ForegroundColor Green
    } else {
        Write-Host "[MISS] $($dep.Name)" -ForegroundColor Red
        Write-Host "       Tai tai: $($dep.Url)" -ForegroundColor Yellow
        Write-Host "       Giai nen vao: $($dep.Dir)" -ForegroundColor Yellow
        $missing += $dep.Name
    }
}

# ==== Third-party (auto-built) ====
Write-Host ""
Write-Host "--- Third-party (OpenCV, Boost, spdlog, fmt, ...) ---" -ForegroundColor Magenta
if (Test-Path "$root\third_party\install") {
    Write-Host "[OK]   Third-party da build" -ForegroundColor Green
} else {
    Write-Host "[INFO] Chua build. Chay lenh sau trong x64 VS Developer Shell:" -ForegroundColor Yellow
    Write-Host '       cmake -S deps -B third_party/build -G Ninja' -ForegroundColor White
    Write-Host '       cmake --build third_party/build' -ForegroundColor White
    Write-Host '       Hoac: .\build.ps1 release (tu dong build deps)' -ForegroundColor White
}

# ==== Models ====
Write-Host ""
Write-Host "--- Models ---" -ForegroundColor Magenta
if (Test-Path "$root\models\*.onnx" -or Test-Path "$root\src\include\models\*.onnx") {
    Write-Host "[OK]   Model files found" -ForegroundColor Green
} else {
    Write-Host "[INFO] Chua co model files (.onnx)" -ForegroundColor Yellow
    Write-Host "       Copy model vao thu muc models\" -ForegroundColor Yellow
}

# ==== Summary ====
Write-Host ""
Write-Host "============================================" -ForegroundColor Cyan
if ($missing.Count -eq 0) {
    Write-Host "  Tat ca dependencies da san sang!" -ForegroundColor Green
    Write-Host "  Chay: .\build.ps1 release" -ForegroundColor Green
} else {
    Write-Host "  Con $($missing.Count) dependency can tai thu cong:" -ForegroundColor Yellow
    foreach ($m in $missing) { Write-Host "    - $m" -ForegroundColor Yellow }
    Write-Host ""
    Write-Host "  Sau khi tai xong, chay lai script nay de kiem tra." -ForegroundColor Yellow
}
Write-Host "============================================" -ForegroundColor Cyan
Write-Host ""
