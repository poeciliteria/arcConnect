// Führt Maus- und Tastatureingaben des Viewers per SendInput aus.
#pragma once

#include <windows.h>

#include <cstdint>
#include <mutex>
#include <set>
#include <tuple>

namespace arc {

class InputInjector {
public:
    // Bildschirmbereich (im virtuellen Desktop), auf den sich x/y beziehen.
    void set_target(RECT rect, int frame_width, int frame_height);

    void mouse_move(int x, int y);
    void mouse_button(int button, bool down);
    void mouse_wheel(int delta);
    void key(std::uint16_t vk, std::uint16_t scancode, bool down, bool extended);

    // Alle noch gedrückten Tasten loslassen (bei Sitzungsende wichtig,
    // sonst bleibt z. B. Strg "hängen").
    void release_all();

private:
    using KeyId = std::tuple<std::uint16_t, std::uint16_t, bool>;
    void send_key(const KeyId& k, bool down);
    void send_button(int button, bool down);

    std::mutex mutex_;
    RECT rect_{};
    int frame_w_ = 0;
    int frame_h_ = 0;
    std::set<KeyId> pressed_keys_;
    std::set<int> pressed_buttons_;
};

}  // namespace arc
