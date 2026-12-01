// arcConnect Viewer – zeigt den entfernten Bildschirm und sendet Maus und
// Tastatur zurück. Reines Win32, kein UI-Framework nötig.

#include "../common/args.hpp"
#include "../common/protocol.hpp"
#include "../common/ws_client.hpp"

#include <windows.h>
#include <windowsx.h>
#include <turbojpeg.h>

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace proto = arc::proto;

namespace {

constexpr UINT WM_APP_FRAME = WM_APP + 1;   // neues Bild liegt bereit
constexpr UINT WM_APP_STATUS = WM_APP + 2;  // Statustext hat sich geändert
constexpr UINT WM_APP_CLOSED = WM_APP + 3;  // Verbindung beendet

struct Frame {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;  // BGRX, von oben nach unten
};

struct Viewer {
    HWND hwnd = nullptr;
    arc::WsClient client;

    // Vom Netzwerk-Thread geschrieben, vom UI-Thread gelesen.
    std::mutex mutex;
    Frame incoming;
    bool has_incoming = false;
    std::wstring status = L"Warte auf Bestätigung am ferngewarteten PC ...";

    // Nur im UI-Thread benutzt.
    Frame shown;
    RECT dest{};  // wo das Bild im Fenster gezeichnet wird
    bool active = false;
    std::set<std::pair<WPARAM, LPARAM>> pressed;  // gedrückte Tasten (für Fokusverlust)

    void set_status(const std::wstring& s) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            status = s;
        }
        PostMessageW(hwnd, WM_APP_STATUS, 0, 0);
    }

    // --- Senden -----------------------------------------------------------

    void send_mouse_move(int x, int y) {
        std::string m = proto::begin(proto::MsgType::MouseMove);
        proto::put_u16(m, static_cast<std::uint16_t>(x));
        proto::put_u16(m, static_cast<std::uint16_t>(y));
        client.send_binary(std::move(m));
    }

    void send_button(proto::MouseBtn b, bool down) {
        std::string m = proto::begin(proto::MsgType::MouseButton);
        proto::put_u8(m, static_cast<std::uint8_t>(b));
        proto::put_u8(m, down ? 1 : 0);
        client.send_binary(std::move(m));
    }

    void send_wheel(int delta) {
        std::string m = proto::begin(proto::MsgType::MouseWheel);
        proto::put_u16(m, static_cast<std::uint16_t>(static_cast<std::int16_t>(delta)));
        client.send_binary(std::move(m));
    }

    void send_key(WPARAM vk, LPARAM lp, bool down) {
        std::string m = proto::begin(proto::MsgType::Key);
        proto::put_u16(m, static_cast<std::uint16_t>(vk));
        proto::put_u16(m, static_cast<std::uint16_t>((lp >> 16) & 0xFF));  // Scancode
        proto::put_u8(m, down ? 1 : 0);
        proto::put_u8(m, ((lp >> 24) & 1) ? 1 : 0);  // erweiterte Taste (z. B. Pfeiltasten)
        client.send_binary(std::move(m));
    }

    // Fensterkoordinaten -> Pixel im entfernten Bild. false, wenn außerhalb.
    bool to_remote(int cx, int cy, int& rx, int& ry) const {
        int dw = dest.right - dest.left, dh = dest.bottom - dest.top;
        if (shown.width == 0 || dw <= 0 || dh <= 0) return false;
        rx = std::clamp(MulDiv(cx - dest.left, shown.width, dw), 0, shown.width - 1);
        ry = std::clamp(MulDiv(cy - dest.top, shown.height, dh), 0, shown.height - 1);
        return cx >= dest.left && cx < dest.right && cy >= dest.top && cy < dest.bottom;
    }

    // --- Zeichnen ---------------------------------------------------------

    void paint(HDC dc) {
        RECT client_rect;
        GetClientRect(hwnd, &client_rect);
        int cw = client_rect.right, ch = client_rect.bottom;
        HBRUSH black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));

        if (shown.width == 0 || !active) {
            FillRect(dc, &client_rect, black);
            std::wstring text;
            {
                std::lock_guard<std::mutex> lock(mutex);
                text = status;
            }
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(220, 220, 220));
            DrawTextW(dc, text.c_str(), -1, &client_rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            return;
        }

        // Seitenverhältnis erhalten, Rest schwarz füllen.
        double scale = std::min(static_cast<double>(cw) / shown.width,
                                static_cast<double>(ch) / shown.height);
        int w = std::max(1, static_cast<int>(shown.width * scale));
        int h = std::max(1, static_cast<int>(shown.height * scale));
        dest = {(cw - w) / 2, (ch - h) / 2, (cw - w) / 2 + w, (ch - h) / 2 + h};

        RECT bars[4] = {{0, 0, cw, dest.top}, {0, dest.bottom, cw, ch},
                        {0, dest.top, dest.left, dest.bottom}, {dest.right, dest.top, cw, dest.bottom}};
        for (auto& r : bars) if (r.right > r.left && r.bottom > r.top) FillRect(dc, &r, black);

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = shown.width;
        bi.bmiHeader.biHeight = -shown.height;  // negativ = von oben nach unten
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        StretchDIBits(dc, dest.left, dest.top, w, h, 0, 0, shown.width, shown.height,
                      shown.pixels.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    }

    void release_all_keys() {
        for (auto& [vk, lp] : pressed) send_key(vk, lp, false);
        pressed.clear();
    }
};

Viewer* g_viewer = nullptr;

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Viewer& v = *g_viewer;
    switch (msg) {
        case WM_APP_FRAME: {
            {
                std::lock_guard<std::mutex> lock(v.mutex);
                if (v.has_incoming) {
                    std::swap(v.shown, v.incoming);
                    v.has_incoming = false;
                }
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_APP_STATUS:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_APP_CLOSED:
            v.active = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        case WM_ERASEBKGND:
            return 1;  // verhindert Flackern; paint() füllt selbst
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            v.paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;

        // --- Maus ---------------------------------------------------------
        case WM_MOUSEMOVE: {
            int x, y;
            if (v.active && v.to_remote(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), x, y)) v.send_mouse_move(x, y);
            return 0;
        }
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN:
        case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: {
            if (!v.active) return 0;
            bool down = (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN);
            auto b = (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) ? proto::MouseBtn::Left
                   : (msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP) ? proto::MouseBtn::Right
                                                                    : proto::MouseBtn::Middle;
            int x, y;
            v.to_remote(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), x, y);
            v.send_mouse_move(x, y);
            v.send_button(b, down);
            if (down) SetCapture(hwnd); else if (!(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) ReleaseCapture();
            return 0;
        }
        case WM_MOUSEWHEEL:
            if (v.active) v.send_wheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;

        // --- Tastatur -----------------------------------------------------
        case WM_KEYDOWN: case WM_SYSKEYDOWN:
            if (v.active) {
                v.pressed.insert({wp, lp & 0x01FF0000});  // nur Scancode + erweitert merken
                v.send_key(wp, lp, true);
            }
            return 0;  // auch Alt/F10 nicht lokal auswerten (kein Fenstermenü)
        case WM_KEYUP: case WM_SYSKEYUP:
            if (v.active) {
                v.pressed.erase({wp, lp & 0x01FF0000});
                v.send_key(wp, lp, false);
            }
            return 0;
        case WM_SYSCHAR:
            return 0;  // kein Piepton bei Alt+Taste
        case WM_KILLFOCUS:
            // Sonst blieben z. B. Strg oder Alt auf dem Host gedrückt.
            if (v.active) v.release_all_keys();
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

void usage() {
    std::cout <<
        "arcConnect Viewer\n\n"
        "  arc-viewer --relay <server[:port]> [--code <sitzungscode>] [--ca <ca.pem>]\n\n"
        "  --relay  Adresse des Relay-Servers, z. B. relay.example.com:8443\n"
        "  --code   Sitzungscode vom Host (wird sonst abgefragt)\n"
        "  --ca     CA-/Serverzertifikat (PEM) für selbstsignierte Relays.\n"
        "           Ohne Angabe wird der Windows-Zertifikatsspeicher verwendet.\n";
}

}  // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    arc::Args args(argc, argv);
    if (args.has("help") || !args.has("relay")) {
        usage();
        return args.has("help") ? 0 : 1;
    }

    std::string code = args.get("code");
    if (code.empty()) {
        std::cout << "Sitzungscode: " << std::flush;
        std::getline(std::cin, code);
    }
    code.erase(std::remove_if(code.begin(), code.end(), [](char c) { return c < '0' || c > '9'; }),
               code.end());
    if (code.size() != 9) {
        std::cerr << "Der Sitzungscode muss 9 Ziffern haben." << std::endl;
        return 1;
    }

    auto [host, port] = arc::split_host_port(args.get("relay"), std::to_string(proto::kDefaultPort));
    arc::WsClient::Options opt;
    opt.host = host;
    opt.port = port;
    opt.ca_file = args.get("ca");

    Viewer viewer;
    g_viewer = &viewer;

    // --- Verbindung und Kopplung -------------------------------------------
    std::string err, reply;
    std::cout << "Verbinde mit Relay " << host << ":" << port << " ..." << std::endl;
    if (!viewer.client.connect(opt, err)) {
        std::cerr << "Verbindung fehlgeschlagen: " << err << std::endl;
        return 1;
    }
    if (!viewer.client.send_text_sync("HELLO " + std::string(proto::kVersion) + " viewer " + code, err) ||
        !viewer.client.read_text_sync(reply, err)) {
        std::cerr << "Anmeldung fehlgeschlagen: " << err << std::endl;
        return 1;
    }
    if (reply != "JOINED") {
        std::cerr << "Relay meldet: " << reply << std::endl;
        return 1;
    }
    std::cout << "Verbunden. Warte auf Bestätigung am ferngewarteten PC ..." << std::endl;

    // --- Fenster ------------------------------------------------------------
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);  // lokaler Zeiger zeigt die Position
    wc.lpszClassName = L"arcConnectViewer";
    RegisterClassExW(&wc);

    std::wstring title = L"arcConnect – Sitzung " + widen(code.substr(0, 3) + " " + code.substr(3, 3) +
                                                          " " + code.substr(6, 3));
    viewer.hwnd = CreateWindowExW(0, wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 1280, 800, nullptr, nullptr, inst, nullptr);
    if (!viewer.hwnd) {
        std::cerr << "Fenster konnte nicht erstellt werden." << std::endl;
        return 1;
    }
    ShowWindow(viewer.hwnd, SW_SHOW);

    // --- Netzwerk-Thread ----------------------------------------------------
    tjhandle tj = tjInitDecompress();

    viewer.client.start(
        [&](bool binary, std::string msg) {
            if (!binary) {
                if (msg == "PEER_LEFT") {
                    viewer.set_status(L"Der ferngewartete PC hat die Verbindung beendet.");
                    PostMessageW(viewer.hwnd, WM_APP_CLOSED, 0, 0);
                }
                return;
            }
            if (msg.empty()) return;
            auto type = static_cast<proto::MsgType>(static_cast<std::uint8_t>(msg[0]));

            if (type == proto::MsgType::Accept) {
                viewer.set_status(L"Verbunden, warte auf erstes Bild ...");
                // "active" wird im UI-Thread gesetzt, sobald das erste Bild da ist
                return;
            }
            if (type == proto::MsgType::Reject) {
                viewer.set_status(L"Die Verbindung wurde am ferngewarteten PC abgelehnt.");
                PostMessageW(viewer.hwnd, WM_APP_CLOSED, 0, 0);
                return;
            }
            if (type != proto::MsgType::Frame) return;

            proto::Reader r(std::string_view(msg).substr(1));
            int w = r.u16(), h = r.u16();
            if (!r.ok() || w == 0 || h == 0) return;
            auto jpeg = r.rest();

            Frame f;
            f.width = w;
            f.height = h;
            f.pixels.resize(static_cast<std::size_t>(w) * h * 4);
            int rc = tjDecompress2(tj, reinterpret_cast<const unsigned char*>(jpeg.data()),
                                   static_cast<unsigned long>(jpeg.size()), f.pixels.data(), w, w * 4,
                                   h, TJPF_BGRX, TJFLAG_FASTDCT);
            // Bestätigen, damit der Host das nächste Bild schickt.
            viewer.client.send_binary(proto::begin(proto::MsgType::FrameAck));
            if (rc != 0) return;
            {
                std::lock_guard<std::mutex> lock(viewer.mutex);
                viewer.incoming = std::move(f);
                viewer.has_incoming = true;
            }
            PostMessageW(viewer.hwnd, WM_APP_FRAME, 0, 0);
        },
        [&](const std::string& reason) {
            viewer.set_status(L"Verbindung beendet: " + widen(reason));
            PostMessageW(viewer.hwnd, WM_APP_CLOSED, 0, 0);
        });

    // --- Nachrichtenschleife ------------------------------------------------
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        // Erstes Bild nach Bestätigung schaltet die Eingabe frei.
        if (m.message == WM_APP_FRAME && m.hwnd == viewer.hwnd) viewer.active = viewer.client.is_open();
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    if (viewer.active) viewer.release_all_keys();
    viewer.client.close();
    tjDestroy(tj);
    return 0;
}
