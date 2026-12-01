// End-to-End-Test für das Relay: startet keine Prozesse selbst, sondern
// erwartet einen laufenden Relay (siehe README, Abschnitt "Test").
//
//   arc-relay-test --relay localhost:8443 --ca relay-cert.pem
//
// Prüft Kopplung per Sitzungscode, Weiterleitung in beide Richtungen,
// KICK, PEER_LEFT und die Sperre nach zu vielen falschen Codes.

#include "../common/args.hpp"
#include "../common/protocol.hpp"
#include "../common/ws_client.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <iostream>
#include <mutex>
#include <string>

namespace proto = arc::proto;
using namespace std::chrono_literals;

namespace {

int g_failures = 0;

void check(bool cond, const std::string& what) {
    std::cout << (cond ? "  ok    " : "  FEHLER ") << what << std::endl;
    if (!cond) ++g_failures;
}

// Client mit Empfangswarteschlange.
struct TestClient {
    arc::WsClient ws;
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::pair<bool, std::string>> inbox;
    bool closed = false;

    bool open(const arc::WsClient::Options& o, const std::string& hello, std::string& reply) {
        std::string err;
        if (!ws.connect(o, err)) { std::cerr << "connect: " << err << std::endl; return false; }
        if (!ws.send_text_sync(hello, err) || !ws.read_text_sync(reply, err)) {
            std::cerr << "hello: " << err << std::endl;
            return false;
        }
        ws.start([this](bool b, std::string s) {
                     std::lock_guard<std::mutex> l(m);
                     inbox.emplace_back(b, std::move(s));
                     cv.notify_all();
                 },
                 [this](const std::string&) {
                     std::lock_guard<std::mutex> l(m);
                     closed = true;
                     cv.notify_all();
                 });
        return true;
    }

    bool next(std::pair<bool, std::string>& out, std::chrono::milliseconds t = 3000ms) {
        std::unique_lock<std::mutex> l(m);
        if (!cv.wait_for(l, t, [&] { return !inbox.empty(); })) return false;
        out = std::move(inbox.front());
        inbox.pop_front();
        return true;
    }

    bool wait_closed(std::chrono::milliseconds t = 3000ms) {
        std::unique_lock<std::mutex> l(m);
        return cv.wait_for(l, t, [&] { return closed; });
    }
};

std::string hello(const std::string& role, const std::string& code = {}) {
    return "HELLO " + std::string(proto::kVersion) + " " + role + (code.empty() ? "" : " " + code);
}

}  // namespace

int main(int argc, char** argv) {
    arc::Args args(argc, argv);
    auto [h, p] = arc::split_host_port(args.get("relay", "localhost"), "8443");
    arc::WsClient::Options o{h, p, args.get("ca")};

    std::cout << "Kopplung" << std::endl;
    TestClient host, viewer;
    std::string reply;
    check(host.open(o, hello("host"), reply) && reply.rfind("CODE ", 0) == 0, "Host erhält Code");
    std::string code = reply.size() > 5 ? reply.substr(5) : "";
    check(code.size() == 9, "Code hat 9 Ziffern");

    check(viewer.open(o, hello("viewer", code), reply) && reply == "JOINED", "Viewer koppelt mit Code");
    std::pair<bool, std::string> msg;
    check(host.next(msg) && !msg.first && msg.second == "PEER_JOINED", "Host erhält PEER_JOINED");

    std::cout << "Weiterleitung" << std::endl;
    std::string frame = proto::begin(proto::MsgType::Frame);
    proto::put_u16(frame, 2);
    proto::put_u16(frame, 1);
    frame += std::string(100000, '\x42');
    host.ws.send_binary(frame);
    check(viewer.next(msg) && msg.first && msg.second == frame, "Host -> Viewer (100 kB Binär)");
    viewer.ws.send_binary(proto::begin(proto::MsgType::FrameAck));
    check(host.next(msg) && msg.first && msg.second == proto::begin(proto::MsgType::FrameAck),
          "Viewer -> Host");

    std::cout << "Zweiter Viewer bei besetztem Host" << std::endl;
    {
        TestClient v2;
        check(v2.open(o, hello("viewer", code), reply) && reply == "ERROR host is busy", "wird abgewiesen");
    }

    std::cout << "KICK" << std::endl;
    host.ws.send_text("KICK");
    check(viewer.wait_closed(), "Viewer wird getrennt");

    std::cout << "Neuer Viewer, dann Host weg" << std::endl;
    TestClient v3;
    check(v3.open(o, hello("viewer", code), reply) && reply == "JOINED", "Code nach KICK wieder nutzbar");
    check(host.next(msg) && msg.second == "PEER_JOINED", "Host erhält PEER_JOINED");
    host.ws.close();
    check(v3.next(msg) && msg.second == "PEER_LEFT", "Viewer erhält PEER_LEFT");
    check(v3.wait_closed(), "Viewer wird danach getrennt");

    std::cout << "Schutz gegen Durchprobieren" << std::endl;
    {
        TestClient v;
        check(v.open(o, hello("viewer", code), reply) && reply == "ERROR invalid session code",
              "Code nach Host-Ende ungültig");
    }
    int invalid = 1;
    for (; invalid < 10; ++invalid) {
        TestClient v;
        if (!v.open(o, hello("viewer", "000000000"), reply)) break;
        if (reply != "ERROR invalid session code") break;
    }
    check(reply == "ERROR too many attempts, try again later",
          "Sperre nach " + std::to_string(invalid) + " Fehlversuchen");

    std::cout << (g_failures ? "FEHLGESCHLAGEN" : "Alle Tests bestanden") << std::endl;
    return g_failures ? 1 : 0;
}
