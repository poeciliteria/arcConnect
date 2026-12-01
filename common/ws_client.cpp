#include "ws_client.hpp"

#include "protocol.hpp"

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>

#include <deque>

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#endif

namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
using tcp = boost::asio::ip::tcp;

namespace arc {

namespace {

#ifdef _WIN32
// OpenSSL kennt unter Windows den Zertifikatsspeicher des Systems nicht.
// Wir kopieren daher die vertrauenswürdigen Stammzertifikate ("ROOT") hinein,
// damit z. B. Let's-Encrypt-Zertifikate ohne --ca funktionieren.
void load_windows_root_certs(ssl::context& ctx) {
    HCERTSTORE store = CertOpenSystemStoreW(0, L"ROOT");
    if (!store) return;
    X509_STORE* x509_store = SSL_CTX_get_cert_store(ctx.native_handle());
    PCCERT_CONTEXT cert = nullptr;
    while ((cert = CertEnumCertificatesInStore(store, cert)) != nullptr) {
        const unsigned char* p = cert->pbCertEncoded;
        X509* x509 = d2i_X509(nullptr, &p, static_cast<long>(cert->cbCertEncoded));
        if (x509) {
            X509_STORE_add_cert(x509_store, x509);
            X509_free(x509);
        }
    }
    CertCloseStore(store, 0);
}
#endif

}  // namespace

struct WsClient::Impl {
    net::io_context ioc;
    ssl::context ctx{ssl::context::tls_client};
    std::unique_ptr<websocket::stream<ssl::stream<tcp::socket>>> ws;
    beast::flat_buffer buffer;

    struct Outgoing {
        bool binary;
        std::string data;
    };
    std::deque<Outgoing> queue;
    bool writing = false;
    bool closing = false;
    bool close_sent = false;

    MessageHandler on_message;
    ClosedHandler on_closed;
    WsClient* owner = nullptr;

    void do_read() {
        ws->async_read(buffer, [this](beast::error_code ec, std::size_t) {
            if (ec) return finish(ec == websocket::error::closed ? "Verbindung geschlossen"
                                                                 : ec.message());
            bool binary = ws->got_binary();
            std::string msg = beast::buffers_to_string(buffer.data());
            buffer.consume(buffer.size());
            if (on_message) on_message(binary, std::move(msg));
            do_read();
        });
    }

    void enqueue(bool binary, std::string data) {
        if (closing) return;
        queue.push_back({binary, std::move(data)});
        if (!writing) do_write();
    }

    void do_write() {
        writing = true;
        ws->binary(queue.front().binary);
        ws->async_write(net::buffer(queue.front().data), [this](beast::error_code ec, std::size_t) {
            writing = false;
            if (ec) {
                queue.clear();
                return;  // der Lesevorgang meldet den Fehler
            }
            queue.pop_front();
            if (!queue.empty() && !closing) return do_write();
            if (closing) do_close();
        });
    }

    void request_close() {
        if (closing) return;
        closing = true;
        queue.clear();
        if (!writing) do_close();
    }

    void do_close() {
        if (close_sent) return;
        close_sent = true;
        ws->async_close(websocket::close_code::normal, [](beast::error_code) {});
    }

    void finish(const std::string& reason) {
        owner->open_ = false;
        closing = true;
        if (on_closed) on_closed(reason);
    }
};

WsClient::WsClient() : impl_(std::make_unique<Impl>()) { impl_->owner = this; }

WsClient::~WsClient() { close(); }

bool WsClient::connect(const Options& opt, std::string& err) {
    try {
        auto& ctx = impl_->ctx;
        ctx.set_options(ssl::context::default_workarounds | ssl::context::no_sslv2 |
                        ssl::context::no_sslv3 | ssl::context::no_tlsv1 |
                        ssl::context::no_tlsv1_1);
        ctx.set_verify_mode(ssl::verify_peer);
        if (!opt.ca_file.empty()) {
            ctx.load_verify_file(opt.ca_file);
        } else {
            ctx.set_default_verify_paths();
#ifdef _WIN32
            load_windows_root_certs(ctx);
#endif
        }

        impl_->ws = std::make_unique<websocket::stream<ssl::stream<tcp::socket>>>(impl_->ioc, ctx);
        auto& ws = *impl_->ws;

        tcp::resolver resolver(impl_->ioc);
        auto endpoints = resolver.resolve(opt.host, opt.port);
        net::connect(beast::get_lowest_layer(ws), endpoints);
        beast::get_lowest_layer(ws).set_option(tcp::no_delay(true));

        // SNI setzen und Hostnamen im Zertifikat prüfen.
        if (!SSL_set_tlsext_host_name(ws.next_layer().native_handle(), opt.host.c_str())) {
            err = "SNI konnte nicht gesetzt werden";
            return false;
        }
        ws.next_layer().set_verify_callback(ssl::host_name_verification(opt.host));
        ws.next_layer().handshake(ssl::stream_base::client);

        ws.set_option(websocket::stream_base::decorator([](websocket::request_type& req) {
            req.set(beast::http::field::user_agent, "arcConnect");
        }));
        ws.read_message_max(proto::kMaxMessageSize);
        ws.handshake(opt.host + ":" + opt.port, "/");

        // Toten Relay erkennen: nach 30 s ohne Daten Ping senden, dann trennen.
        websocket::stream_base::timeout to{};
        to.handshake_timeout = std::chrono::seconds(30);
        to.idle_timeout = std::chrono::seconds(30);
        to.keep_alive_pings = true;
        ws.set_option(to);

        open_ = true;
        return true;
    } catch (const boost::system::system_error& e) {
        err = e.code().message();
        if (e.code().category() == net::error::get_ssl_category())
            err += " (Zertifikat ungültig oder nicht vertrauenswürdig? Siehe --ca)";
    } catch (const std::exception& e) {
        err = e.what();
    }
    return false;
}

bool WsClient::send_text_sync(const std::string& text, std::string& err) {
    beast::error_code ec;
    impl_->ws->text(true);
    impl_->ws->write(net::buffer(text), ec);
    if (ec) err = ec.message();
    return !ec;
}

bool WsClient::read_text_sync(std::string& out, std::string& err) {
    beast::error_code ec;
    beast::flat_buffer buf;
    impl_->ws->read(buf, ec);
    if (ec) {
        err = ec.message();
        return false;
    }
    if (!impl_->ws->got_text()) {
        err = "unerwartete Binärnachricht";
        return false;
    }
    out = beast::buffers_to_string(buf.data());
    return true;
}

void WsClient::start(MessageHandler on_message, ClosedHandler on_closed) {
    impl_->on_message = std::move(on_message);
    impl_->on_closed = std::move(on_closed);
    impl_->do_read();
    thread_ = std::thread([this] { impl_->ioc.run(); });
}

void WsClient::send(bool binary, std::string data) {
    net::post(impl_->ioc, [this, binary, d = std::move(data)]() mutable {
        impl_->enqueue(binary, std::move(d));
    });
}

void WsClient::close() {
    if (thread_.joinable()) {
        net::post(impl_->ioc, [this] { impl_->request_close(); });
        // Spätestens nach 3 s hart beenden, falls der Relay nicht antwortet.
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (open_ && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        impl_->ioc.stop();
        thread_.join();
    }
    open_ = false;
}

}  // namespace arc
