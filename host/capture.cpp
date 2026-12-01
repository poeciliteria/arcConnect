#include "capture.hpp"

#include <sstream>

using Microsoft::WRL::ComPtr;

namespace arc {

namespace {
std::string hr_text(const char* what, HRESULT hr) {
    std::ostringstream s;
    s << what << " fehlgeschlagen (HRESULT 0x" << std::hex << static_cast<unsigned long>(hr) << ")";
    return s.str();
}
}  // namespace

void DesktopDuplicator::reset() {
    if (dup_) dup_->ReleaseFrame();  // falls noch ein Bild gehalten wird (ignoriert Fehler)
    staging_.Reset();
    dup_.Reset();
    context_.Reset();
    device_.Reset();
    has_frame_ = false;
}

bool DesktopDuplicator::init(std::string& err) {
    reset();

    ComPtr<IDXGIFactory1> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) { err = hr_text("CreateDXGIFactory1", hr); return false; }

    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput> output;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        if (SUCCEEDED(adapter->EnumOutputs(0, &output))) break;
        adapter.Reset();
    }
    if (!output) { err = "Kein Bildschirm gefunden"; return false; }

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                  D3D_FEATURE_LEVEL_10_0};
    hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels,
                           ARRAYSIZE(levels), D3D11_SDK_VERSION, &device_, nullptr, &context_);
    if (FAILED(hr)) { err = hr_text("D3D11CreateDevice", hr); return false; }

    ComPtr<IDXGIOutput1> output1;
    hr = output.As(&output1);
    if (FAILED(hr)) { err = hr_text("IDXGIOutput1", hr); return false; }

    hr = output1->DuplicateOutput(device_.Get(), &dup_);
    if (FAILED(hr)) {
        err = hr_text("DuplicateOutput", hr);
        if (hr == E_ACCESSDENIED)
            err += " – Sperrbildschirm/UAC aktiv oder Prozess läuft nicht auf dem Benutzerdesktop";
        dup_.Reset();
        return false;
    }

    DXGI_OUTPUT_DESC odesc{};
    output->GetDesc(&odesc);
    rect_ = odesc.DesktopCoordinates;

    DXGI_OUTDUPL_DESC ddesc{};
    dup_->GetDesc(&ddesc);
    width_ = static_cast<int>(ddesc.ModeDesc.Width);
    height_ = static_cast<int>(ddesc.ModeDesc.Height);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = ddesc.ModeDesc.Width;
    td.Height = ddesc.ModeDesc.Height;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;  // Format der Desktop Duplication
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    hr = device_->CreateTexture2D(&td, nullptr, &staging_);
    if (FAILED(hr)) { err = hr_text("CreateTexture2D", hr); dup_.Reset(); return false; }

    return true;
}

DesktopDuplicator::Result DesktopDuplicator::acquire(unsigned timeout_ms) {
    if (!dup_) return Result::Lost;

    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    HRESULT hr = dup_->AcquireNextFrame(timeout_ms, &info, &resource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return Result::NoChange;
    if (FAILED(hr)) return Result::Lost;

    Result result = Result::NoChange;
    // LastPresentTime == 0 bedeutet: nur der Mauszeiger hat sich bewegt.
    if (info.LastPresentTime.QuadPart != 0 || !has_frame_) {
        ComPtr<ID3D11Texture2D> tex;
        if (SUCCEEDED(resource.As(&tex))) {
            context_->CopyResource(staging_.Get(), tex.Get());
            has_frame_ = true;
            result = Result::NewFrame;
        }
    }
    dup_->ReleaseFrame();
    return result;
}

bool DesktopDuplicator::map(const std::uint8_t*& data, int& pitch) {
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(context_->Map(staging_.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    data = static_cast<const std::uint8_t*>(m.pData);
    pitch = static_cast<int>(m.RowPitch);
    return true;
}

void DesktopDuplicator::unmap() { context_->Unmap(staging_.Get(), 0); }

}  // namespace arc
