// arcConnect Host – der PC, der ferngewartet wird.
//
// Meldet sich beim Relay an, zeigt den Sitzungscode an und wartet auf einen
// Viewer. Jede Verbindung muss am Host per Dialog bestätigt werden. Erst dann
// werden Bilder gesendet und Eingaben ausgeführt.

#include "../common/args.hpp"
#include "../common/protocol.hpp"
#include "../common/ws_client.hpp"
#include "capture.hpp"
#include "input.hpp"

#include <windows.h>
#include <turbojpeg.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

using namespace std::chrono_literals;
namespace proto = arc::proto;

namespace {

enum class State { Idle, Pending, Active };

std::atomic<bool> g_running{true};

BOOL WINAPI on_console_ctrl(DWORD) {
    g_running = false;
    return TRUE;
}

std::string format_code(const std::string& c) {
    if (c.size() != 9) return c;
    return c.substr(0, 3) + " " + c.substr(3, 3) + " " + c.substr(6, 3);
}

void usage() {
    std::cout <<
        "arcConnect Host\n\n"
        "  arc-host --relay <server[:port]> [--ca <ca.pem>] [--fps 15] [--quality 70]\n\n"
        "  --relay    Adresse des Relay-Servers, z. B. relay.example.com:8443\n"
        "  --ca       CA-/Serverzertifikat (PEM) für selbstsignierte Relays.\n"
        "             Ohne Angabe wird der Windows-Zertifikatsspeicher verwendet.\n"
        "  --fps      Maximale Bilder pro Sekunde (1-60, Standard 15)\n"
        "  --quality  JPEG-Qualität (10-95, Standard 70)\n";
}

// Komprimiert das aktuelle Bild und baut eine Frame-Nachricht.
bool encode_frame(arc::DesktopDuplicator& dup, tjhandle tj, int quality, std::string& out) {
    const std::uint8_t* data = nullptr;
    int pitch = 0;
    if (!dup.map(data, pitch)) return false;

    unsigned char* jpeg = nullptr;
    unsigned long jpeg_size = 0;
    int rc = tjCompress2(tj, data, dup.width(), pitch, dup.height(), TJPF_BGRX, &jpeg, &jpeg_size,
                         TJSAMP_420, quality, TJFLAG_FASTDCT);
    dup.unmap();
    if (rc != 0) {
        std::cerr << "JPEG-Fehler: " << tjGetErrorStr2(tj) << std::endl;
        if (jpeg) tjFree(jpeg);
        return false;
    }

    out = proto::begin(proto::MsgType::Frame);
    proto::put_u16(out, static_cast<std::uint16_t>(dup.width()));
    proto::put_u16(out, static_cast<std::uint16_t>(dup.height()));
    out.append(reinterpret_cast<const char*>(jpeg), jpeg_size);
    tjFree(jpeg);
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    // Echte Pixelkoordinaten, auch bei 125 %/150 % Skalierung.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    arc::Args args(argc, argv);
    if (args.has("help") || !args.has("relay")) {
        usage();
        return args.has("help") ? 0 : 1;
    }

    const int fps = std::clamp(args.get_int("fps", 15), 1, 60);
    const int quality = std::clamp(args.get_int("quality", 70), 10, 95);
    const auto frame_interval = std::chrono::milliseconds(1000 / fps);

    auto [host, port] = arc::split_host_port(args.get("relay"), std::to_string(proto::kDefaultPort));
    arc::WsClient::Options opt;
    opt.host = host;
    opt.port = port;
    opt.ca_file = args.get("ca");

    SetConsoleCtrlHandler(on_console_ctrl, TRUE);

    // --- Verbindung zum Relay und Anmeldung --------------------------------
    arc::WsClient client;
    std::string err;
    std::cout << "Verbinde mit Relay " << host << ":" << port << " ..." << std::endl;
    if (!client.connect(opt, err)) {
        std::cerr << "Verbindung fehlgeschlagen: " << err << std::endl;
        return 1;
    }
    std::string reply;
    if (!client.send_text_sync("HELLO " + std::string(proto::kVersion) + " host", err) ||
        !client.read_text_sync(reply, err)) {
        std::cerr << "Anmeldung fehlgeschlagen: " << err << std::endl;
        return 1;
    }
    if (reply.rfind("CODE ", 0) != 0) {
        std::cerr << "Relay meldet: " << reply << std::endl;
        return 1;
    }
    const std::string code = reply.substr(5);

    std::cout << "\n  Sitzungscode:  " << format_code(code) << "\n\n"
              << "Geben Sie diesen Code nur an Personen weiter, denen Sie vertrauen.\n"
              << "Jede Verbindung muss hier zusätzlich bestätigt werden. Beenden mit Strg+C.\n"
              << std::endl;

    // --- Zustand, der zwischen Netzwerk- und Hauptthread geteilt wird ------
    std::atomic<State> state{State::Idle};
    std::atomic<int> credits{0};          // wie viele Bilder unterwegs sein dürfen
    std::atomic<bool> force_frame{false}; // nächstes Bild sofort senden
    std::atomic<unsigned> pairing_id{0};  // unterscheidet aufeinanderfolgende Viewer
    arc::InputInjector input;

    auto end_session = [&](const char* why) {
        if (state.exchange(State::Idle) == State::Active) std::cout << why << std::endl;
        input.release_all();
        credits = 0;
    };

    auto on_message = [&](bool binary, std::string msg) {
        if (!binary) {
            if (msg == "PEER_JOINED") {
                unsigned id = ++pairing_id;
                state = State::Pending;
                std::cout << "Ein Viewer möchte sich verbinden ..." << std::endl;
                // Dialog in eigenem Thread, damit das Netzwerk weiterläuft.
                std::thread([&, id] {
                    int r = MessageBoxW(nullptr,
                                        L"Ein Fernwartungs-Viewer möchte sich mit diesem PC verbinden.\n\n"
                                        L"Er kann dann Ihren Bildschirm sehen und Maus und Tastatur steuern.\n\n"
                                        L"Verbindung zulassen?",
                                        L"arcConnect", MB_YESNO | MB_ICONWARNING | MB_TOPMOST |
                                                           MB_SETFOREGROUND | MB_DEFBUTTON2);
                    if (pairing_id != id || state != State::Pending) return;  // Viewer schon weg
                    if (r == IDYES) {
                        credits = 2;
                        force_frame = true;
                        state = State::Active;
                        client.send_binary(proto::begin(proto::MsgType::Accept));
                        std::cout << ">> Fernwartung AKTIV. Strg+C beendet sie sofort." << std::endl;
                    } else {
                        state = State::Idle;
                        client.send_binary(proto::begin(proto::MsgType::Reject));
                        client.send_text("KICK");
                        std::cout << "Verbindung abgelehnt." << std::endl;
                    }
                }).detach();
            } else if (msg == "PEER_LEFT") {
                ++pairing_id;
                end_session("Viewer hat die Verbindung beendet.");
            }
            return;
        }

        if (msg.empty()) return;
        proto::Reader r(std::string_view(msg).substr(1));
        auto type = static_cast<proto::MsgType>(static_cast<std::uint8_t>(msg[0]));

        if (type == proto::MsgType::FrameAck) {
            if (credits < 2) ++credits;
            return;
        }
        if (state != State::Active) return;  // Eingaben nur nach Bestätigung

        switch (type) {
            case proto::MsgType::MouseMove: {
                int x = r.u16(), y = r.u16();
                if (r.ok()) input.mouse_move(x, y);
                break;
            }
            case proto::MsgType::MouseButton: {
                int b = r.u8();
                bool down = r.u8() != 0;
                if (r.ok()) input.mouse_button(b, down);
                break;
            }
            case proto::MsgType::MouseWheel: {
                int d = r.i16();
                if (r.ok()) input.mouse_wheel(d);
                break;
            }
            case proto::MsgType::Key: {
                auto vk = r.u16();
                auto scan = r.u16();
                bool down = r.u8() != 0;
                bool ext = r.u8() != 0;
                if (r.ok()) input.key(vk, scan, down, ext);
                break;
            }
            default:
                break;
        }
    };

    client.start(on_message, [&](const std::string& reason) {
        std::cerr << "Verbindung zum Relay verloren: " << reason << std::endl;
        g_running = false;
    });

    // --- Aufnahmeschleife ---------------------------------------------------
    tjhandle tj = tjInitCompress();
    arc::DesktopDuplicator dup;
    bool dirty = false;
    auto last_sent = std::chrono::steady_clock::now() - 1s;
    std::string frame;

    while (g_running) {
        if (!dup.ready()) {
            if (!dup.init(err)) {
                // z. B. während Sperrbildschirm oder UAC-Abfrage
                std::this_thread::sleep_for(500ms);
                continue;
            }
            input.set_target(dup.desktop_rect(), dup.width(), dup.height());
            dirty = true;
        }

        switch (dup.acquire(50)) {
            case arc::DesktopDuplicator::Result::NewFrame: dirty = true; break;
            case arc::DesktopDuplicator::Result::Lost: dup.reset(); continue;
            case arc::DesktopDuplicator::Result::NoChange: break;
        }

        if (force_frame.exchange(false)) dirty = true;

        auto now = std::chrono::steady_clock::now();
        if (state == State::Active && dirty && dup.has_frame() && credits > 0 &&
            now - last_sent >= frame_interval) {
            if (encode_frame(dup, tj, quality, frame)) {
                --credits;
                client.send_binary(std::move(frame));
                frame.clear();
                last_sent = now;
                dirty = false;
            }
        }
    }

    // --- Aufräumen ----------------------------------------------------------
    input.release_all();
    tjDestroy(tj);
    std::cout << "Beende ..." << std::endl;
    client.close();
    return 0;
}
