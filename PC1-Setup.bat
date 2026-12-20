@echo off
chcp 65001 >nul 2>&1
title CapkfaPlus - PC1 Setup (Game PC)
color 0A

echo ============================================
echo   CapkfaPlus 2PC Setup - PC1 (Game PC)
echo ============================================
echo.

:: Show all IPv4 addresses
echo [1] IP Address cua PC nay:
echo --------------------------------------------
for /f "tokens=2 delims=:" %%a in ('ipconfig ^| findstr /i "IPv4"') do (
    echo     %%a
)
echo.

:: Check if NDI Tools is installed
echo [2] Kiem tra NDI Screen Capture:
echo --------------------------------------------
if exist "%ProgramFiles%\NDI\NDI 5 Tools\Screen Capture\NDI Screen Capture.exe" (
    echo     NDI Screen Capture: DA CAI DAT
    set "NDI_PATH=%ProgramFiles%\NDI\NDI 5 Tools\Screen Capture\NDI Screen Capture.exe"
) else if exist "%ProgramFiles%\NDI\NDI Tools\Screen Capture\NDI Screen Capture.exe" (
    echo     NDI Screen Capture: DA CAI DAT
    set "NDI_PATH=%ProgramFiles%\NDI\NDI Tools\Screen Capture\NDI Screen Capture.exe"
) else if exist "%ProgramFiles(x86)%\NDI\NDI 5 Tools\Screen Capture\NDI Screen Capture.exe" (
    echo     NDI Screen Capture: DA CAI DAT
    set "NDI_PATH=%ProgramFiles(x86)%\NDI\NDI 5 Tools\Screen Capture\NDI Screen Capture.exe"
) else (
    echo     NDI Screen Capture: CHUA CAI DAT
    echo.
    echo     Hay tai NDI Tools tai: https://ndi.video/tools/
    echo     Cai dat xong chay lai file nay.
    set "NDI_PATH="
)
echo.

:: Show firewall status
echo [3] Firewall:
echo --------------------------------------------
echo     Hay dam bao Windows Firewall cho phep NDI.
echo     Neu PC2 khong thay NDI stream, tat Firewall tam thoi.
echo.

:: Instructions
echo ============================================
echo   HUONG DAN:
echo ============================================
echo.
echo   1. Chay NDI Screen Capture tren PC nay
echo   2. Tren PC2 (chay CapkfaPlus):
echo      - Capture mode: NDI
echo      - NDI source: ten PC nay (hien o duoi)
echo      - Commander: USB serial (COM)
echo   3. Cam MAKCU:
echo      - USB data: cam vao PC nay (PC1)
echo      - USB control: cam vao PC2
echo.

:: Show computer name (NDI source name)
echo   Ten NDI source: %COMPUTERNAME%
echo.
echo ============================================
echo.

if defined NDI_PATH (
    set /p LAUNCH="Ban co muon chay NDI Screen Capture? (Y/N): "
    if /i "!LAUNCH!"=="Y" (
        start "" "%NDI_PATH%"
        echo NDI Screen Capture da khoi dong!
    )
)

echo.
pause
