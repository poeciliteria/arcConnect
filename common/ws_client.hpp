// WebSocket-über-TLS-Client für Host und Viewer.
//
// Verbindungsaufbau und Anmeldung laufen synchron im aufrufenden Thread.
// Danach übernimmt start() einen eigenen Netzwerk-Thread: eingehende
// Nachrichten kommen über einen Callback (im Netzwerk-Thread), send() ist
// aus jedem Thread aufrufbar.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace arc {

class WsClient {
public:
    struct Options {
        std::string host;
        std::string port = "8443";
        std::string ca_file;  // leer = Zertifikatsspeicher des Systems verwenden
    };

    using MessageHandler = std::function<void(bool binary, std::string data)>;
    using ClosedHandler = std::function<void(const std::string& reason)>;

    WsClient();
    ~WsClient();
    WsClient(const WsClient&) = delete;
    WsClient& operator=(const WsClient&) = delete;

    // TCP-Verbindung, TLS (mit Zertifikats- und Hostnamenprüfung) und
    // WebSocket-Handshake. Gibt bei Fehler false zurück und setzt err.
    bool connect(const Options& opt, std::string& err);

    // Nur vor start(): eine Textnachricht senden bzw. synchron empfangen.
    bool send_text_sync(const std::string& text, std::string& err);
    bool read_text_sync(std::string& out, std::string& err);

    // Startet den Netzwerk-Thread.
    void start(MessageHandler on_message, ClosedHandler on_closed);

    void send(bool binary, std::string data);
    void send_text(std::string text) { send(false, std::move(text)); }
    void send_binary(std::string data) { send(true, std::move(data)); }

    // Verbindung sauber schließen und auf den Netzwerk-Thread warten.
    void close();

    bool is_open() const { return open_; }

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::thread thread_;
    std::atomic<bool> open_{false};
};

}  // namespace arc
