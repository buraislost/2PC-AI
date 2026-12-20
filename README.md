# CapkfaPlus - AI Aim Assist

## Yêu cầu hệ thống

- **OS**: Windows 10/11 (x64)
- **GPU**: NVIDIA (có CUDA) hoặc Intel (OpenVINO)
- **Visual Studio 2022** (Community trở lên) với C++ Desktop workload
- **CUDA Toolkit 12.x** — https://developer.nvidia.com/cuda-downloads
- **CMake 3.25+** và **Ninja** (đi kèm VS 2022)
- **Git** với Git LFS

## Setup nhanh

### Bước 1: Clone repo

```powershell
git clone https://github.com/buraislost/2PC-AI.git
cd 2PC-AI
```

### Bước 2: Chạy script setup tự động

```powershell
.\Setup-Dependencies.ps1
```

Script sẽ tự động tải và giải nén:
- Medius C API SDK (DLL + import lib)
- TensorRT 10
- ONNX Runtime
- OpenVINO
- NDI SDK
- cuDNN
- TBB (Threading Building Blocks)

### Bước 3: Build third-party dependencies

```powershell
# Mở x64 Native Tools Command Prompt for VS 2022, rồi chạy:
cmake -S deps -B third_party/build -G Ninja
cmake --build third_party/build
```

Hoặc dùng build script (tự chạy deps nếu chưa có):

```powershell
.\build.ps1 release
```

### Bước 4: Build app

```powershell
.\build.ps1 release
```

Output: `cmake-build-release/src/capkfa_plus/CapkfaPlus.exe`

### Bước 5: Copy runtime files

Copy vào cùng thư mục với `CapkfaPlus.exe`:
- `medius_capi.dll` (từ `deps/medius/lib/`)
- Model files (`.onnx`) vào thư mục `models/`
- `config.json` (tự tạo khi chạy lần đầu)

## Cấu trúc thư mục dependencies

```
library/
├── CUDNN/          # cuDNN v9.12
│   └── bin/12.9/   # cudnn64_9.dll, cudnn_*_9.dll
├── NDI/            # NDI SDK 6
│   ├── Include/    # Processing.NDI.Lib.h
│   ├── Lib/x64/    # Processing.NDI.Lib.x64.lib
│   └── Bin/        # Processing.NDI.Lib.x64.dll
├── ONNX/           # ONNX Runtime 1.x
│   ├── include/    # onnxruntime_cxx_api.h
│   └── lib/        # onnxruntime.lib
├── TensorRT/       # TensorRT 10.x
│   ├── include/    # NvInfer.h
│   └── lib/        # nvinfer_10.dll, nvonnxparser_10.dll
├── TBB/            # Intel TBB
│   └── bin/        # tbb12.dll
└── openvino/       # OpenVINO 2024.x
    └── runtime/    # openvino.dll, plugins

deps/
└── medius/
    ├── include/    # medius.h (header)
    └── lib/        # medius_capi.dll, medius_capi.dll.lib

third_party/        # Auto-built by cmake (OpenCV, Boost, spdlog, fmt, etc.)
└── install/
```

## Setup 2 PC

```
PC1 (Game)                              PC2 (CapkfaPlus)
┌──────────┐                            ┌──────────┐
│  Game     │                            │ CapkfaPlus│
│  NDI      │── LAN ──────────────────→  │  NDI mode │
│  Screen   │                            │           │
│  Capture  │                            │   COM ────│── MAKCU ──→ PC1
└──────────┘                            └──────────┘
```

### PC1 (máy chơi game):
1. Cài [NDI Tools](https://ndi.video/tools/) (miễn phí)
2. Chạy **NDI Screen Capture**
3. Cắm MAKCU USB data vào PC1
4. Chạy `PC1-Setup.bat` để xem IP và tên NDI source

### PC2 (máy chạy CapkfaPlus):
1. Clone repo, build app
2. Cắm MAKCU USB control vào PC2
3. Trong app:
   - Capture mode → **NDI**
   - NDI source → tên PC1
   - Commander → **USB serial** (COM)
4. Đảm bảo 2 PC cùng mạng LAN (Ethernet tốt nhất)

### Không có PC2 (chạy 1 PC):
- Capture mode → **DXGI**
- Commander → **USB serial** (COM) hoặc **Medius**

## Commander modes

| Mode | Thiết bị | Kết nối |
|------|----------|---------|
| USB serial (COM) | KmBox/MAKCU (firmware gốc) | USB serial COM port |
| Network | KmBox NET | Ethernet/WiFi (IP:Port) |
| Medius | MAKCU (firmware Medius) | USB auto-detect |

## Stealth Mode

App có chế độ tàng hình — ẩn cửa sổ khỏi screen capture/streaming/screenshot.
Toggle bằng icon trên title bar.

## Troubleshooting

### App không khởi động
- Chạy với quyền **Administrator** (chuột phải → Run as administrator)
- Kiểm tra `medius_capi.dll` nằm cùng thư mục exe

### Linker error LNK1104
- App đang chạy, exe bị lock. Kill trước: `Stop-Process -Name CapkfaPlus -Force`
- Hoặc rename: `Rename-Item CapkfaPlus.exe CapkfaPlus_prev.exe`

### Medius "Device not connected"
- Kiểm tra MAKCU đã flash firmware Medius chưa
- Kiểm tra USB cable
- Thử chọn Medius mode rồi nhấn Reconnect
- Xem console log để biết chi tiết lỗi

### Chuột bị "chết" khi detect enemy
- Đã fix bằng RemoveStaleCommands — dedup serial queue
- Nếu vẫn xảy ra, giảm inference FPS hoặc tăng baud rate

### Windows Defender chặn medius_capi.dll
- False positive — DLL giao tiếp USB HID nên bị flag
- Chọn "Allow on device" trong Windows Security

## Ngôn ngữ
- Code và comments: English
- UI và docs: Tiếng Việt
