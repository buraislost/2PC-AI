#include <Windows.h>
#include <iostream>
#include <atomic>

std::atomic<bool> running(true);
HHOOK keyboardHook = NULL;

LRESULT CALLBACK KeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode >= 0) {
        KBDLLHOOKSTRUCT* kbd = (KBDLLHOOKSTRUCT*)lParam;
        
        if (wParam == WM_KEYDOWN) {
            std::cout << "Key pressed: ";
            
            if (kbd->vkCode >= 'A' && kbd->vkCode <= 'Z') {
                std::cout << (char)kbd->vkCode;
            } else if (kbd->vkCode >= '0' && kbd->vkCode <= '9') {
                std::cout << (char)kbd->vkCode;
            } else {
                switch(kbd->vkCode) {
                    case VK_SPACE: std::cout << "SPACE"; break;
                    case VK_RETURN: std::cout << "ENTER"; break;
                    case VK_ESCAPE: std::cout << "ESC"; break;
                    case VK_BACK: std::cout << "BACKSPACE"; break;
                    case VK_TAB: std::cout << "TAB"; break;
                    case VK_SHIFT: std::cout << "SHIFT"; break;
                    case VK_CONTROL: std::cout << "CTRL"; break;
                    case VK_MENU: std::cout << "ALT"; break;
                    case VK_LEFT: std::cout << "LEFT"; break;
                    case VK_RIGHT: std::cout << "RIGHT"; break;
                    case VK_UP: std::cout << "UP"; break;
                    case VK_DOWN: std::cout << "DOWN"; break;
                    default: std::cout << "VK_" << kbd->vkCode; break;
                }
            }
            
            std::cout << std::endl;
            
            if (kbd->vkCode == VK_ESCAPE) {
                std::cout << "Exiting..." << std::endl;
                running = false;
            }
        }
    }
    
    return CallNextHookEx(keyboardHook, nCode, wParam, lParam);
}

int main() {
    std::cout << "Simple Keyboard Listener" << std::endl;
    std::cout << "Press ESC to exit" << std::endl << std::endl;
    
    keyboardHook = SetWindowsHookEx(WH_KEYBOARD_LL, KeyboardProc, GetModuleHandle(NULL), 0);
    
    if (!keyboardHook) {
        std::cerr << "Failed to install hook!" << std::endl;
        return 1;
    }
    
    MSG msg;
    while (running && GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    
    UnhookWindowsHookEx(keyboardHook);
    
    return 0;
}