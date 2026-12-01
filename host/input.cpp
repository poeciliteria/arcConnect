#include "input.hpp"

#include <algorithm>

namespace arc {

void InputInjector::set_target(RECT rect, int frame_width, int frame_height) {
    std::lock_guard<std::mutex> lock(mutex_);
    rect_ = rect;
    frame_w_ = frame_width;
    frame_h_ = frame_height;
}

void InputInjector::mouse_move(int x, int y) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (frame_w_ <= 0 || frame_h_ <= 0) return;

    x = std::clamp(x, 0, frame_w_ - 1);
    y = std::clamp(y, 0, frame_h_ - 1);
    // Bildpixel -> Desktop-Pixel (bei gleicher Auflösung 1:1)
    long dx = rect_.left + MulDiv(x, rect_.right - rect_.left, frame_w_);
    long dy = rect_.top + MulDiv(y, rect_.bottom - rect_.top, frame_h_);

    // Absolute Koordinaten sind auf 0..65535 über den virtuellen Desktop normiert.
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = std::max(2, GetSystemMetrics(SM_CXVIRTUALSCREEN));
    int vh = std::max(2, GetSystemMetrics(SM_CYVIRTUALSCREEN));

    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = MulDiv(dx - vx, 65535, vw - 1);
    in.mi.dy = MulDiv(dy - vy, 65535, vh - 1);
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    SendInput(1, &in, sizeof(in));
}

void InputInjector::send_button(int button, bool down) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    switch (button) {
        case 0: in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP; break;
        case 1: in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP; break;
        case 2: in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP; break;
        default: return;
    }
    SendInput(1, &in, sizeof(in));
}

void InputInjector::mouse_button(int button, bool down) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (button < 0 || button > 2) return;
    if (down) pressed_buttons_.insert(button); else pressed_buttons_.erase(button);
    send_button(button, down);
}

void InputInjector::mouse_wheel(int delta) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_WHEEL;
    in.mi.mouseData = static_cast<DWORD>(delta);
    SendInput(1, &in, sizeof(in));
}

void InputInjector::send_key(const KeyId& k, bool down) {
    auto [vk, scan, extended] = k;
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    if (scan != 0) {
        // Scancodes sind unabhängig vom Tastaturlayout des Viewers.
        in.ki.wScan = scan;
        in.ki.dwFlags = KEYEVENTF_SCANCODE;
    } else {
        in.ki.wVk = vk;
    }
    if (extended) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    if (!down) in.ki.dwFlags |= KEYEVENTF_KEYUP;
    SendInput(1, &in, sizeof(in));
}

void InputInjector::key(std::uint16_t vk, std::uint16_t scancode, bool down, bool extended) {
    std::lock_guard<std::mutex> lock(mutex_);
    KeyId k{vk, scancode, extended};
    if (down) pressed_keys_.insert(k); else pressed_keys_.erase(k);
    send_key(k, down);
}

void InputInjector::release_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& k : pressed_keys_) send_key(k, false);
    for (int b : pressed_buttons_) send_button(b, false);
    pressed_keys_.clear();
    pressed_buttons_.clear();
}

}  // namespace arc
