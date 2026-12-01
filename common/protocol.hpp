// arcConnect – gemeinsames Nachrichtenformat für Relay, Host und Viewer.
//
// Ablauf:
//   1. Client verbindet sich per WebSocket über TLS (wss://) mit dem Relay.
//   2. Erste Nachricht (Text):
//        Host:   "HELLO arc/1 host"
//        Viewer: "HELLO arc/1 viewer <sitzungscode>"
//   3. Antworten des Relays (Text):
//        an Host:   "CODE <sitzungscode>", später "PEER_JOINED" / "PEER_LEFT"
//        an Viewer: "JOINED" oder "ERROR <grund>", später "PEER_LEFT"
//   4. Danach leitet das Relay alle Binärnachrichten 1:1 an die Gegenseite weiter.
//      Das erste Byte ist der Nachrichtentyp (MsgType), alle Zahlen sind
//      Little Endian.
//   5. Der Host kann den Viewer mit der Textnachricht "KICK" trennen lassen.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace arc::proto {

inline constexpr std::string_view kVersion = "arc/1";
inline constexpr std::size_t kMaxMessageSize = 16 * 1024 * 1024;  // 16 MiB
inline constexpr unsigned short kDefaultPort = 8443;

enum class MsgType : std::uint8_t {
    Frame = 1,        // Host -> Viewer: u16 breite, u16 höhe, JPEG-Daten
    MouseMove = 2,    // Viewer -> Host: u16 x, u16 y (Pixel im übertragenen Bild)
    MouseButton = 3,  // Viewer -> Host: u8 taste (0 links, 1 rechts, 2 mitte), u8 gedrückt
    MouseWheel = 4,   // Viewer -> Host: i16 delta (Vielfache von WHEEL_DELTA = 120)
    Key = 5,          // Viewer -> Host: u16 vk, u16 scancode, u8 gedrückt, u8 erweitert
    FrameAck = 6,     // Viewer -> Host: Bild empfangen (Flusskontrolle)
    Accept = 7,       // Host -> Viewer: Sitzung am Host bestätigt
    Reject = 8,       // Host -> Viewer: Sitzung am Host abgelehnt
};

enum class MouseBtn : std::uint8_t { Left = 0, Right = 1, Middle = 2 };

// --- Kodierung -------------------------------------------------------------

inline std::string begin(MsgType t) { return std::string(1, static_cast<char>(t)); }

inline void put_u8(std::string& s, std::uint8_t v) { s.push_back(static_cast<char>(v)); }

inline void put_u16(std::string& s, std::uint16_t v) {
    s.push_back(static_cast<char>(v & 0xFF));
    s.push_back(static_cast<char>((v >> 8) & 0xFF));
}

// --- Dekodierung -----------------------------------------------------------

class Reader {
public:
    explicit Reader(std::string_view data) : d_(data) {}

    bool ok() const { return ok_; }
    std::size_t remaining() const { return pos_ <= d_.size() ? d_.size() - pos_ : 0; }
    std::string_view rest() const { return d_.substr(pos_ <= d_.size() ? pos_ : d_.size()); }

    std::uint8_t u8() {
        if (remaining() < 1) { ok_ = false; return 0; }
        return static_cast<std::uint8_t>(d_[pos_++]);
    }
    std::uint16_t u16() {
        if (remaining() < 2) { ok_ = false; return 0; }
        auto lo = static_cast<std::uint8_t>(d_[pos_]);
        auto hi = static_cast<std::uint8_t>(d_[pos_ + 1]);
        pos_ += 2;
        return static_cast<std::uint16_t>(lo | (hi << 8));
    }
    std::int16_t i16() { return static_cast<std::int16_t>(u16()); }

private:
    std::string_view d_;
    std::size_t pos_ = 0;
    bool ok_ = true;
};

}  // namespace arc::proto
