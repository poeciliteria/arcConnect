// arcConnect Relay
//
// Kleiner WebSocket-über-TLS-Server. Host und Viewer verbinden sich beide von
// sich aus hierher (keine Portfreigaben am Kunden-PC nötig). Das Relay vergibt
// pro Host einen zufälligen, 9-stelligen Sitzungscode und koppelt einen Viewer,
// der diesen Code kennt. Danach werden Binärnachrichten unverändert
// weitergeleitet.
//
// Läuft auf Linux und Windows. Einthreadig: alle Sitzungen leben auf einem
// io_context, daher sind keine Locks nötig.

#include "../common/args.hpp"
#include "../common/protocol.hpp"

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <chrono>
#include <csignal>
#include <ctime>
#include <deque>
#include <iomanip>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>

namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
using tcp = boost::asio::ip::tcp;
using Clock = std::chrono::steady_clock;

namespace {

// Höchstens so viele ungültige Codes pro IP-Adresse innerhalb des Zeitfensters.
constexpr int kMaxFailedAttempts = 5;
constexpr auto kFailWindow = std::chrono::minutes(10);
// Wenn sich beim Empfänger mehr als so viele Bytes stauen, wird getrennt.
constexpr std::size_t kMaxQueuedBytes = 64 * 1024 * 1024;

void log(const std::string& msg) {
    auto t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    std::cout << std::put_time(&tm, "%Y-%m-%d %H:%M:%S") << "  " << msg << std::endl;
}

// Codes im Log nur teilweise zeigen.
std::string mask(const std::string& code) {
    return code.size() > 3 ? code.substr(0, 3) + std::string(code.size() - 3, '*') : code;
}

class Session;

// Zentrale Zustände des Relays (nur aus dem io_context-Thread benutzt).
struct Registry {
    std::unordered_map<std::string, std::weak_ptr<Session>> hosts;  // Code -> Host

    struct FailInfo {
        int count = 0;
        Clock::time_point window_start;
    };
    std::unordered_map<std::string, FailInfo> fails;  // IP -> Fehlversuche

    std::mt19937_64 rng{std::random_device{}()};

    std::string new_code() {
        std::uniform_int_distribution<std::uint32_t> dist(100000000u, 999999999u);
        for (;;) {
            std::string c = std::to_string(dist(rng));
            auto it = hosts.find(c);
            if (it == hosts.end() || it->second.expired()) return c;
        }
    }

    bool blocked(const std::string& ip) {
        auto it = fails.find(ip);
        if (it == fails.end()) return false;
        if (Clock::now() - it->second.window_start > kFailWindow) {
            fails.erase(it);
            return false;
        }
        return it->second.count >= kMaxFailedAttempts;
    }

    void record_failure(const std::string& ip) {
        auto now = Clock::now();
        if (fails.size() > 10000) {  // gelegentlich aufräumen
            for (auto it = fails.begin(); it != fails.end();) {
                it = (now - it->second.window_start > kFailWindow) ? fails.erase(it) : std::next(it);
            }
        }
        auto& f = fails[ip];
        if (f.count == 0 || now - f.window_start > kFailWindow) {
            f.count = 0;
            f.window_start = now;
        }
        ++f.count;
    }
};

class Session : public std::enable_shared_from_this<Session> {
public:
    enum class Role { Unknown, Host, Viewer };

    Session(tcp::socket&& socket, ssl::context& ctx, Registry& reg)
        : ws_(std::move(socket), ctx), reg_(reg) {
        beast::error_code ec;
        auto ep = beast::get_lowest_layer(ws_).socket().remote_endpoint(ec);
        ip_ = ec ? "?" : ep.address().to_string();
    }

    void run() {
        // Zeitlimit für TLS-Handshake.
        beast::get_lowest_layer(ws_).expires_after(std::chrono::seconds(20));
        ws_.next_layer().async_handshake(
            ssl::stream_base::server,
            beast::bind_front_handler(&Session::on_tls_handshake, shared_from_this()));
    }

    // Nachricht in die Sendewarteschlange stellen.
    void send(bool binary, std::shared_ptr<const std::string> data) {
        if (closing_ || !open_) return;
        queued_bytes_ += data->size();
        if (queued_bytes_ > kMaxQueuedBytes) {
            log("[" + ip_ + "] Empfänger zu langsam, trenne");
            close(false);
            return;
        }
        queue_.push_back({binary, std::move(data)});
        if (queue_.size() == 1) do_write();
    }

    void send_text(const std::string& text) {
        send(false, std::make_shared<const std::string>(text));
    }

    // Schließt die Verbindung. Mit flush=true werden bereits eingereihte
    // Nachrichten (z. B. eine Fehlermeldung) vorher noch zugestellt.
    void close(bool flush = true) {
        if (closing_) return;
        closing_ = true;
        if (!flush) {
            // Laufenden Schreibvorgang nicht unterbrechen, den Rest verwerfen.
            while (queue_.size() > (writing_ ? 1u : 0u)) queue_.pop_back();
        }
        if (!writing_ && queue_.empty()) do_close();
        // sonst: do_close() sobald die Warteschlange leer ist (on_write)
    }

    // Wird vom Partner aufgerufen, wenn dieser die Verbindung verliert.
    void peer_left() {
        peer_.reset();
        send_text("PEER_LEFT");
        if (role_ == Role::Viewer) close();  // ohne Host hat der Viewer nichts mehr zu tun
    }

    bool has_peer() const { return !peer_.expired(); }
    void set_peer(const std::shared_ptr<Session>& p) { peer_ = p; }

private:
    struct Outgoing {
        bool binary;
        std::shared_ptr<const std::string> data;
    };

    void on_tls_handshake(beast::error_code ec) {
        if (ec) return log("[" + ip_ + "] TLS-Handshake fehlgeschlagen: " + ec.message());

        beast::get_lowest_layer(ws_).expires_never();
        ws_.set_option(websocket::stream_base::timeout::suggested(beast::role_type::server));
        ws_.set_option(websocket::stream_base::decorator([](websocket::response_type& res) {
            res.set(beast::http::field::server, "arcConnect-relay");
        }));
        ws_.read_message_max(arc::proto::kMaxMessageSize);
        ws_.async_accept(beast::bind_front_handler(&Session::on_accept, shared_from_this()));
    }

    void on_accept(beast::error_code ec) {
        if (ec) return log("[" + ip_ + "] WebSocket-Handshake fehlgeschlagen: " + ec.message());
        open_ = true;
        do_read();
    }

    void do_read() {
        ws_.async_read(buffer_, beast::bind_front_handler(&Session::on_read, shared_from_this()));
    }

    void on_read(beast::error_code ec, std::size_t) {
        if (ec) return on_disconnect(ec);

        std::string msg = beast::buffers_to_string(buffer_.data());
        buffer_.consume(buffer_.size());
        bool binary = ws_.got_binary();

        if (role_ == Role::Unknown) {
            if (binary || !handle_hello(msg)) return;  // handle_hello schließt bei Fehler
        } else if (binary) {
            if (auto p = peer_.lock()) p->send(true, std::make_shared<const std::string>(std::move(msg)));
        } else if (role_ == Role::Host && msg == "KICK") {
            if (auto p = peer_.lock()) {
                log("[" + ip_ + "] Host trennt Viewer (Code " + mask(code_) + ")");
                peer_.reset();
                p->set_peer(nullptr);
                p->close();
            }
        }
        if (!closing_) do_read();
    }

    bool handle_hello(const std::string& msg) {
        std::istringstream in(msg);
        std::string hello, version, role, code;
        in >> hello >> version >> role >> code;

        if (hello != "HELLO" || version != arc::proto::kVersion) {
            send_text("ERROR unsupported protocol");
            close();
            return false;
        }

        if (role == "host") {
            role_ = Role::Host;
            code_ = reg_.new_code();
            reg_.hosts[code_] = shared_from_this();
            log("[" + ip_ + "] Host angemeldet, Code " + mask(code_));
            send_text("CODE " + code_);
            return true;
        }

        if (role == "viewer") {
            if (reg_.blocked(ip_)) {
                log("[" + ip_ + "] Viewer abgewiesen: zu viele Fehlversuche");
                send_text("ERROR too many attempts, try again later");
                close();
                return false;
            }
            auto it = reg_.hosts.find(code);
            auto host = (it == reg_.hosts.end()) ? nullptr : it->second.lock();
            if (!host) {
                reg_.record_failure(ip_);
                log("[" + ip_ + "] Viewer mit ungültigem Code");
                send_text("ERROR invalid session code");
                close();
                return false;
            }
            if (host->has_peer()) {
                send_text("ERROR host is busy");
                close();
                return false;
            }
            role_ = Role::Viewer;
            code_ = code;
            peer_ = host;
            host->set_peer(shared_from_this());
            log("[" + ip_ + "] Viewer gekoppelt mit Code " + mask(code_));
            send_text("JOINED");
            host->send_text("PEER_JOINED");
            return true;
        }

        send_text("ERROR unknown role");
        close();
        return false;
    }

    void do_write() {
        writing_ = true;
        ws_.binary(queue_.front().binary);
        ws_.async_write(net::buffer(*queue_.front().data),
                        beast::bind_front_handler(&Session::on_write, shared_from_this()));
    }

    void on_write(beast::error_code ec, std::size_t) {
        writing_ = false;
        if (ec) {
            closing_ = true;
            queue_.clear();
            return;  // der ausstehende Lesevorgang schlägt ebenfalls fehl und räumt auf
        }
        queued_bytes_ -= queue_.front().data->size();
        queue_.pop_front();
        if (!queue_.empty()) return do_write();
        if (closing_) do_close();
    }

    void do_close() {
        if (close_started_) return;
        close_started_ = true;
        ws_.async_close(websocket::close_code::normal,
                        [self = shared_from_this()](beast::error_code) {});
    }

    void on_disconnect(beast::error_code ec) {
        closing_ = true;
        if (ec != websocket::error::closed && ec != net::error::operation_aborted)
            log("[" + ip_ + "] Verbindung beendet: " + ec.message());
        else
            log("[" + ip_ + "] Verbindung geschlossen");

        if (role_ == Role::Host) {
            auto it = reg_.hosts.find(code_);
            if (it != reg_.hosts.end() && it->second.lock().get() == this) reg_.hosts.erase(it);
        }
        if (auto p = peer_.lock()) p->peer_left();
        peer_.reset();
    }

    websocket::stream<beast::ssl_stream<beast::tcp_stream>> ws_;
    Registry& reg_;
    beast::flat_buffer buffer_;
    std::deque<Outgoing> queue_;
    std::size_t queued_bytes_ = 0;
    bool writing_ = false;
    bool closing_ = false;
    bool close_started_ = false;
    bool open_ = false;  // WebSocket-Handshake abgeschlossen

    Role role_ = Role::Unknown;
    std::string code_;
    std::string ip_;
    std::weak_ptr<Session> peer_;
};

class Listener : public std::enable_shared_from_this<Listener> {
public:
    Listener(net::io_context& ioc, ssl::context& ctx, tcp::endpoint ep, Registry& reg)
        : ioc_(ioc), ctx_(ctx), acceptor_(ioc), reg_(reg) {
        acceptor_.open(ep.protocol());
        acceptor_.set_option(net::socket_base::reuse_address(true));
        acceptor_.bind(ep);
        acceptor_.listen(net::socket_base::max_listen_connections);
    }

    void run() { do_accept(); }

private:
    void do_accept() {
        acceptor_.async_accept(net::make_strand(ioc_),
                               beast::bind_front_handler(&Listener::on_accept, shared_from_this()));
    }

    void on_accept(beast::error_code ec, tcp::socket socket) {
        if (ec) {
            log("accept: " + ec.message());
        } else {
            std::make_shared<Session>(std::move(socket), ctx_, reg_)->run();
        }
        do_accept();
    }

    net::io_context& ioc_;
    ssl::context& ctx_;
    tcp::acceptor acceptor_;
    Registry& reg_;
};

void usage() {
    std::cout <<
        "arcConnect Relay\n\n"
        "  arc-relay --cert <cert.pem> --key <key.pem> [--port 8443] [--bind 0.0.0.0]\n\n"
        "  --cert   Zertifikatskette im PEM-Format (z. B. fullchain.pem von Let's Encrypt)\n"
        "  --key    Privater Schlüssel im PEM-Format\n"
        "  --port   TCP-Port (Standard 8443)\n"
        "  --bind   Adresse, an die gebunden wird (Standard 0.0.0.0)\n";
}

}  // namespace

int main(int argc, char** argv) {
    arc::Args args(argc, argv);
    if (args.has("help") || !args.has("cert") || !args.has("key")) {
        usage();
        return args.has("help") ? 0 : 1;
    }

    try {
        auto address = net::ip::make_address(args.get("bind", "0.0.0.0"));
        auto port = static_cast<unsigned short>(args.get_int("port", arc::proto::kDefaultPort));

        ssl::context ctx(ssl::context::tls_server);
        ctx.set_options(ssl::context::default_workarounds | ssl::context::no_sslv2 |
                        ssl::context::no_sslv3 | ssl::context::no_tlsv1 |
                        ssl::context::no_tlsv1_1 | ssl::context::single_dh_use);
        ctx.use_certificate_chain_file(args.get("cert"));
        ctx.use_private_key_file(args.get("key"), ssl::context::pem);

        net::io_context ioc{1};
        Registry reg;
        std::make_shared<Listener>(ioc, ctx, tcp::endpoint{address, port}, reg)->run();

        net::signal_set signals(ioc, SIGINT, SIGTERM);
        signals.async_wait([&](beast::error_code, int) {
            log("Beende Relay");
            ioc.stop();
        });

        log("Relay lauscht auf " + address.to_string() + ":" + std::to_string(port));
        ioc.run();
    } catch (const std::exception& e) {
        std::cerr << "Fehler: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
