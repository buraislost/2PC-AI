# CapkfaPlus - AI Aim Assist

## Project Overview
C++ AI aim assist application using TensorRT/ONNX/OpenVINO inference with hardware mouse controller (KmBox/MAKCU/Medius).

## Build
```powershell
.\build.ps1 release    # Release build
.\build.ps1 debug      # Debug build
```
- CMake + Ninja + MSVC (Visual Studio 2022)
- Requires `/await:strict` for C++20 coroutines (WGC capture)
- Output: `cmake-build-release/src/capkfa_plus/CapkfaPlus.exe`
- App manifest requires Administrator elevation

## Architecture
- **Capture**: DXGI Desktop Duplication, WGC (Windows Graphics Capture), NDI, Capture Card
- **Inference**: TensorRT (CUDA), ONNX Runtime, OpenVINO — outputs bounding boxes
- **Movement**: KmBox COM serial, KmBox NET, Medius firmware — hardware mouse controller
- **UI**: ImGui + D3D11

## Key Directories
- `src/capkfa_plus/` — Main application (UI, logic, capture, movement)
- `src/capkfa_plus/Logic/LogicManager.cpp` — Main aim loop (ProcessLoop, ProcessTarget, Move)
- `src/capkfa_plus/Movement/Km.cpp` — Commander router (COM/NET/Medius)
- `src/capkfa_plus/Capture/` — Capture sources (DXGI, WGC, NDI, CaptureCard)
- `src/common/SerialCommander/` — KmBox COM serial (Kmbox.cpp) with async command queue
- `src/common/MediusCommander/` — Medius firmware API wrapper
- `deps/medius/` — Medius C API v3.5.1 SDK (header + DLL)
- `models/` — TensorRT/ONNX model files

## Important Patterns
- Serial commands use async queue (`command_queue_`) with `ProcessCommandQueue()` via boost::asio
- `RemoveStaleCommands()` deduplicates move/lock commands to prevent serial flooding
- `deviceMutex_` is `shared_mutex` — Move/Lock use `shared_lock`, Initialize uses `unique_lock`
- Windows `#define interface struct` conflicts with medius.h — use `#pragma push_macro` workaround
- Config file (`config.json`) is overwritten by app on exit

## Gotchas
- App exe requires admin — `Start-Process -Verb RunAs` or run from elevated terminal
- `medius_capi.dll` must be in same dir as exe
- Kill running app before rebuild: `Stop-Process -Name CapkfaPlus -Force`
- If linker fails LNK1104, rename locked exe: `Rename-Item CapkfaPlus.exe CapkfaPlus_prev.exe`

## 2 PC Setup
PC1 (game) ← MAKCU HID → PC2 (CapkfaPlus). PC2 sees PC1 screen via NDI stream or capture card.
- PC1: Install NDI Screen Capture (free from ndi.video)
- PC2: App capture mode = NDI, commander = COM serial

## Language
User communicates in Vietnamese. Code and comments in English.
