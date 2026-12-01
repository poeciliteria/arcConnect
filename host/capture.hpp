// Bildschirmaufnahme über DXGI Desktop Duplication (ab Windows 8).
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>

namespace arc {

class DesktopDuplicator {
public:
    enum class Result { NewFrame, NoChange, Lost };

    // Erste Grafikkarte mit angeschlossenem Bildschirm, erster Bildschirm.
    bool init(std::string& err);
    void reset();
    bool ready() const { return dup_ != nullptr; }

    // Wartet bis zu timeout_ms auf ein neues Bild und kopiert es in eine
    // CPU-lesbare Textur. Bei Lost (Auflösungswechsel, Sperrbildschirm, UAC
    // ...) muss neu initialisiert werden.
    Result acquire(unsigned timeout_ms);

    bool has_frame() const { return has_frame_; }

    // Zugriff auf das zuletzt kopierte Bild (BGRA, 4 Byte pro Pixel).
    bool map(const std::uint8_t*& data, int& pitch);
    void unmap();

    int width() const { return width_; }
    int height() const { return height_; }
    // Lage des Bildschirms im virtuellen Desktop (für Mauskoordinaten).
    RECT desktop_rect() const { return rect_; }

private:
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> dup_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging_;
    int width_ = 0;
    int height_ = 0;
    RECT rect_{};
    bool has_frame_ = false;
};

}  // namespace arc
