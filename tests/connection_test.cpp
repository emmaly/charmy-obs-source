// SPDX-License-Identifier: GPL-2.0-or-later
// The connection against tests/wsserver, with short waits.
#include "plugin/connection.h"
#include "plugin/http.h"
#include "plugin/secret.h"
#include "tests/check.h"
#include "tests/platform.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <arpa/inet.h>
#include <csignal>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace charmy;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using S = Connection::State;

static const std::string letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
static const std::string token = "cobs_123_" + letters;
static const std::string other = "cobs_456_" + letters;

// Lines is a list that grows from another thread.
class Lines {
public:
    void add(std::string line) {
        static const bool trace = std::getenv("CHARMY_TRACE") != nullptr;
        if (trace) std::fprintf(stderr, "| %s\n", line.c_str());
        const std::lock_guard lock(m_);
        lines_.push_back(std::move(line));
        changed_.notify_all();
    }
    // wait gives the first line from here on that starts so, and goes past it.
    std::optional<std::string> wait(const std::string &start, std::chrono::milliseconds most = 8s) {
        std::unique_lock lock(m_);
        const auto ends = Clock::now() + most;
        for (;;) {
            for (; at_ < lines_.size(); ++at_)
                if (lines_[at_].starts_with(start)) return lines_[at_++];
            if (changed_.wait_until(lock, ends) == std::cv_status::timeout && at_ >= lines_.size()) return std::nullopt;
        }
    }
    // soon waits for a count, and goes past nothing.
    bool soon(const std::string &start, std::size_t most = 1) {
        for (const auto ends = Clock::now() + 8s; count(start) < most; std::this_thread::sleep_for(5ms))
            if (Clock::now() > ends) return false;
        return true;
    }
    std::size_t count(const std::string &start) {
        const std::lock_guard lock(m_);
        return static_cast<std::size_t>(std::count_if(lines_.begin(), lines_.end(), [&](const std::string &l) { return l.starts_with(start); }));
    }
    bool holds(const std::string &part) {
        const std::lock_guard lock(m_);
        return std::any_of(lines_.begin(), lines_.end(), [&](const std::string &l) { return l.find(part) != std::string::npos; });
    }
    std::string last(const std::string &start) {
        const std::lock_guard lock(m_);
        for (auto it = lines_.rbegin(); it != lines_.rend(); ++it)
            if (it->starts_with(start)) return *it;
        return {};
    }
    std::size_t size() {
        const std::lock_guard lock(m_);
        return lines_.size();
    }

private:
    std::mutex m_;
    std::condition_variable changed_;
    std::vector<std::string> lines_;
    std::size_t at_ = 0;
};

// Wsserver is one run of the test server.
class Wsserver {
public:
    explicit Wsserver(const char *mode = "", const std::string &caFile = {}) : program_(CHARMY_WSSERVER, mode, caFile) {
        reader_ = std::thread([this] {
            std::string line;
            char buf[4096];
            for (std::size_t n; (n = program_.read(buf, sizeof buf)) > 0;)
                for (const char c : std::string_view(buf, n)) {
                    if (c != '\n') line += c;
                    else (line.starts_with("did ") ? done_ : lines).add(std::exchange(line, {}));
                }
        });
        const auto said = lines.wait("listening ");
        if (!said) std::abort();
        port = said->substr(10);
    }
    Wsserver(const Wsserver &) = delete;
    Wsserver &operator=(const Wsserver &) = delete;
    ~Wsserver() {
        program_.end();
        reader_.join();
    }
    void tell(const std::string &command) {
        if (!program_.write(command + "\n")) std::abort();
    }
    // did tells, and waits until it is done. It goes past no line of the
    // server's: what a command brings about may be seen before it is done.
    bool did(const std::string &command) {
        tell(command);
        return done_.wait("did " + command).has_value();
    }
    std::string origin(const char *scheme = "http") const { return std::string(scheme) + "://127.0.0.1:" + port; }

    Lines lines;
    std::string port;

private:
    Lines done_;
    platform::Program program_;
    std::thread reader_;
};

// CaFile is a place for the TLS server's throwaway CA.
struct CaFile {
    std::string path = platform::unusedPath().string();
    CaFile() = default;
    CaFile(const CaFile &) = delete;
    CaFile &operator=(const CaFile &) = delete;
    ~CaFile() {
        std::error_code ignored;
        fs::remove(path, ignored);
    }
};

static Timing quick() {
    Timing t;
    t.backoffLeast = 50ms;
    t.backoffMost = 200ms;
    t.busyWait = 1500ms;
    t.dial = 3s;
    return t;
}

// Client is a connection, its folder, and what it called back.
struct Client {
    fs::path folder;
    Connection::Config config;
    Lines said;
    std::atomic<std::uint64_t> session{0};
    std::atomic<bool> stopped{false};
    std::atomic<int> late{0};
    std::function<void(std::uint64_t)> onLive; // set before start
    std::function<void(std::uint64_t)> onLinkDone;
    std::function<void(S)> onStatus;
    std::function<void()> onCommand;
    std::function<void(Clock::duration)> onCame; // how long before
    std::unique_ptr<Connection> connection;

    explicit Client(const std::string &origin, const std::string &tok = token, Timing timing = quick()) {
        folder = platform::makeFolder();
        config.secretFile = folder / "connection.json";
        config.plugin = "0.1.0";
        config.obs = "33.0.1";
        config.timing = timing;
        Secret s;
        s.origin = origin;
        if (!tok.empty()) s = {origin, tok == other ? "456" : "123", "emmaly", tok};
        if (!saveSecret(config.secretFile, s).empty()) std::abort();
    }
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;
    ~Client() {
        if (connection) stop();
        connection.reset();
        CHECK(late == 0);
        CHECK(!said.holds(letters)); // no callback ever has a token
        std::error_code ignored;
        fs::remove_all(folder, ignored);
    }
    void note(std::string line) {
        if (stopped) ++late;
        said.add(std::move(line));
    }
    Connection &start() {
        Connection::Callbacks cb;
        cb.status = [this](S s, const std::string &text) {
            note("status " + std::to_string(static_cast<int>(s)) + " " + text);
            if (onStatus) onStatus(s);
        };
        cb.live = [this](std::uint64_t id) {
            session = id;
            if (onLive) onLive(id);
            note("live " + std::to_string(id));
        };
        cb.closed = [this](std::uint64_t id) { note("closed " + std::to_string(id)); };
        cb.command = [this](std::uint64_t, const wire::Incoming &in, const Came &came) {
            if (onCame) onCame(Clock::now() - came.at); // first, since a test waits for the line
            note("command " + in.id + " " + in.command.op);
            if (onCommand) onCommand();
        };
        cb.linkShow = [this](std::uint64_t id, const std::string &code, const std::string &url, const std::string &host) {
            note("show " + std::to_string(id) + " " + code + " " + url + " " + host);
        };
        cb.linkDone = [this](std::uint64_t id, const std::string &channel, const std::string &login) {
            note("done " + std::to_string(id) + " " + channel + " " + login);
            if (onLinkDone) onLinkDone(id);
        };
        cb.linkFailed = [this](std::uint64_t id, const std::string &text) { note("failed " + std::to_string(id) + " " + text); };
        cb.unrevoked = [this](const std::string &text) { note("unrevoked " + text); };
        cb.refused = [this] { note("refused"); };
        connection = std::make_unique<Connection>(config, std::move(cb));
        CHECK(connection->start().empty());
        return *connection;
    }
    // stop checks that it is quick, and that nothing is called back after it.
    void stop() {
        const auto began = Clock::now();
        connection->stop();
        stopped = true;
        CHECK(Clock::now() - began < 2s);
    }
    // keepsToken tells whether the file holds any token, encrypted or not.
    bool keepsToken() const {
        return file().find(letters) != std::string::npos || loadSecret(config.secretFile).secret.linked();
    }
    std::string file() const {
        std::ifstream in(config.secretFile, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
};

static std::string status(S s) { return "status " + std::to_string(static_cast<int>(s)) + " "; }

// live brings a client up to the hub's first ping.
static bool live(Wsserver &server, Client &client) {
    return server.lines.wait("text {\"type\":\"hello\"") && server.did("ping") && client.said.wait("live ");
}

static std::string doneLink(const std::string &tok, const std::string &id) {
    return R"(poll 200 {"token":")" + tok + R"(","channel_id":")" + id + R"(","channel":"linked_one"})";
}

TEST(hello_is_first_and_quiet_until_the_ping) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(server.lines.wait("dial ") == "dial Bearer " + token);
    CHECK(server.lines.wait("open"));
    const auto hello = server.lines.wait("text ");
    CHECK(hello && hello->find(R"("type":"hello")") != std::string::npos);
    CHECK(hello && hello->find(instanceId()) != std::string::npos && instanceId().size() == 32);
    CHECK(!c.sendReport(0, "{}"));
    CHECK(!c.sendReport(1, "{}"));
    CHECK(!server.lines.wait("text ", 300ms)); // quiet
    CHECK(server.did("ping"));
    CHECK(client.said.wait("live 1"));
    CHECK(server.lines.wait("text ") == R"(text {"type":"pong"})");
    CHECK(c.sendReport(1, R"({"type":"report","n":1})"));
    CHECK(server.lines.wait("text ") == R"(text {"type":"report","n":1})");
    CHECK(client.said.count(status(S::Connected)) == 1);
}

TEST(pings_are_answered_and_commands_come) {
    Wsserver server;
    Client client(server.origin());
    client.start();
    CHECK(live(server, client));
    CHECK(server.lines.wait("text {\"type\":\"pong\"}"));
    CHECK(server.did("ping"));
    CHECK(server.lines.wait("text {\"type\":\"pong\"}"));
    CHECK(server.did("wsping"));
    CHECK(server.lines.wait("wspong hi"));
    CHECK(server.did(R"(text {"type":"command","id":"c1","command":{"op":"mute"}})"));
    CHECK(client.said.wait("command c1 mute"));
    CHECK(server.did("text not json"));
    CHECK(server.did(R"(text {"type":"unknown"})"));
    CHECK(server.did("ping"));
    CHECK(server.lines.wait("text {\"type\":\"pong\"}"));
    CHECK(client.said.count("closed") == 0);
}

TEST(a_report_replaces_one_that_waits) {
    Wsserver server;
    Client client(server.origin());
    client.onLive = [&](std::uint64_t id) { // nothing is sent until this returns
        for (int i = 1; i <= 3; ++i) CHECK(client.connection->sendReport(id, R"({"type":"report","n":)" + std::to_string(i) + "}"));
        CHECK(client.connection->sendResult(id, R"({"type":"result"})"));
        CHECK(!client.connection->sendReport(id + 1, "{}"));
    };
    client.start();
    CHECK(live(server, client));
    CHECK(server.lines.wait(R"(text {"type":"report")") == R"(text {"type":"report","n":3})");
    CHECK(server.lines.wait(R"(text {"type":"result")"));
    CHECK(server.lines.count(R"(text {"type":"report")") == 1);
}

// fnv is FNV-1a, as wsserver's.
static unsigned long long fnv(const std::string &s) {
    std::uint64_t h = 14695981039346656037u;
    for (const char c : s) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211u;
    return h;
}

TEST(a_stalled_server_gets_the_latest_report_whole) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    CHECK(server.did("stall"));
    CHECK(server.did("ping"));
    const std::string pad(200 * 1024, 'x');
    char head[32];
    for (int i = 1; i <= 100; ++i) {
        std::snprintf(head, sizeof head, R"({"type":"report","n":%03d,)", i);
        CHECK(c.sendReport(client.session, head + pad + "}"));
        std::this_thread::sleep_for(5ms);
    }
    std::this_thread::sleep_for(200ms);
    CHECK(server.did("resume"));
    const auto ends = Clock::now() + 8s;
    while (server.lines.last("big ").find("\"n\":100") == std::string::npos && Clock::now() < ends) std::this_thread::sleep_for(10ms);
    const std::string whole = R"({"type":"report","n":100,)" + pad + "}";
    char want[128];
    std::snprintf(want, sizeof want, "big %s %zu %016llx", whole.substr(0, 26).c_str(), whole.size(), fnv(whole));
    CHECK(server.lines.last("big ") == want);
    CHECK(server.lines.count("big ") < 100);
    CHECK(client.said.count("closed") == 0);
}

TEST(pause_holds_back_reports_and_events) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    c.setPaused(true);
    CHECK(server.lines.wait(R"(text {"type":"paused"})"));
    CHECK(!c.sendReport(client.session, R"({"type":"report"})"));
    CHECK(!c.sendEvent(client.session, R"({"type":"event"})"));
    CHECK(c.sendResult(client.session, R"({"type":"result"})"));
    CHECK(server.lines.wait(R"(text {"type":"result"})"));
    c.setPaused(false);
    const auto hello = server.lines.wait(R"(text {"type":"hello")");
    CHECK(hello && hello->find(R"("paused":false)") != std::string::npos);
    CHECK(c.sendReport(client.session, R"({"type":"report"})"));
    CHECK(server.lines.wait(R"(text {"type":"report"})"));
}

TEST(a_pause_before_the_ping_is_told) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(server.lines.wait("text {\"type\":\"hello\""));
    c.setPaused(true);
    CHECK(!server.lines.wait("text ", 200ms));
    CHECK(server.did("ping"));
    CHECK(server.lines.wait(R"(text {"type":"paused"})"));
}

TEST(a_drop_connects_again_and_keeps_nothing) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    const std::uint64_t first = client.session;
    CHECK(server.did("drop"));
    CHECK(client.said.wait("closed 1"));
    CHECK(client.said.wait(status(S::Waiting)));
    CHECK(!c.sendReport(first, R"({"type":"report"})"));
    CHECK(server.lines.wait("open"));
    CHECK(live(server, client));
    CHECK(client.session == 2);
    CHECK(!c.sendReport(first, R"({"type":"report"})"));
    CHECK(server.lines.count(R"(text {"type":"report"})") == 0);
}

TEST(already_connected_waits_longer) {
    Wsserver server;
    Client client(server.origin());
    client.start();
    CHECK(server.lines.wait("text {\"type\":\"hello\""));
    CHECK(server.did("close 4009"));
    CHECK(client.said.wait(status(S::Waiting) + "Another OBS"));
    CHECK(server.lines.wait("closed 1000"));
    const auto began = Clock::now();
    CHECK(server.lines.wait("dial "));
    CHECK(Clock::now() - began > 1300ms);
}

TEST(a_hub_close_connects_again) {
    Wsserver server;
    Client client(server.origin());
    client.start();
    CHECK(live(server, client));
    CHECK(server.did("close 1001"));
    CHECK(client.said.wait("closed 1"));
    CHECK(server.lines.wait("open"));
}

TEST(not_accepted_keeps_the_token_and_tries_again) {
    Wsserver server;
    CHECK(server.did("status 401"));
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(client.said.wait(status(S::Waiting) + "The server did not accept this connection. Connect again if this continues."));
    CHECK(server.lines.wait("dial ") && server.lines.wait("dial "));
    CHECK(c.info().channelId == "123");
    CHECK(loadSecret(client.config.secretFile).secret.token == token);
    CHECK(server.did("status 0"));
    CHECK(server.lines.wait("open"));
}

TEST(a_connection_taken_away_is_told) {
    for (const bool session : {true, false}) {
        Wsserver server;
        Client client(server.origin());
        client.start();
        if (session) CHECK(live(server, client));
        else CHECK(server.lines.wait("text {\"type\":\"hello\""));
        CHECK(server.did("close 1008"));
        CHECK(client.said.soon("refused"));
        CHECK(client.said.wait(status(S::Waiting) + "The server ended this connection."));
        CHECK(client.said.count("closed") == (session ? 1u : 0u));
        CHECK(client.said.count("refused") == 1);
        CHECK(server.lines.wait("dial ")); // and it is tried again
    }
    { // a drop, and then the dial is not accepted
        Wsserver server;
        Client client(server.origin());
        client.start();
        CHECK(live(server, client));
        CHECK(server.did("status 401"));
        CHECK(server.did("drop"));
        CHECK(client.said.wait("closed 1"));
        CHECK(client.said.wait("refused"));
        CHECK(client.said.wait("refused")); // each time
    }
}

TEST(a_connection_lost_is_not_taken_away) {
    for (const char *how : {"drop", "close 1000", "close 1001", "close 4009", "binary"}) {
        Wsserver server;
        Client client(server.origin());
        client.start();
        CHECK(live(server, client));
        CHECK(server.did(how));
        CHECK(client.said.wait("closed 1"));
        CHECK(client.said.wait(status(S::Waiting)));
        CHECK(client.said.count("refused") == 0);
    }
    Wsserver server;
    CHECK(server.did("status 503"));
    Client client(server.origin());
    client.start();
    CHECK(client.said.wait(status(S::Waiting)));
    CHECK(client.said.count("refused") == 0);
}

TEST(not_ready_tries_again) {
    Wsserver server;
    CHECK(server.did("status 503"));
    Client client(server.origin());
    client.start();
    CHECK(client.said.wait(status(S::Waiting) + "The server is not ready."));
    CHECK(server.did("status 0"));
    CHECK(server.lines.wait("open"));
}

TEST(redirects_are_not_followed) {
    Wsserver server;
    CHECK(server.did("status 302"));
    CHECK(server.did("link 302"));
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(client.said.wait(status(S::Waiting) + "The server did not answer as expected."));
    CHECK(c.startLink() != 0);
    CHECK(client.said.wait("failed "));
    CHECK(server.lines.count("followed") == 0);
}

TEST(an_untrusted_certificate_is_refused) {
    const CaFile ca;
    Wsserver server("tls", ca.path);
    Client client(server.origin("https"));
    Connection &c = client.start();
    CHECK(client.said.wait(status(S::Waiting) + "The server's certificate"));
    CHECK(c.startLink() != 0);
    CHECK(client.said.wait("failed "));
    CHECK(server.lines.count("dial") == 0 && server.lines.count("start") == 0);
}

TEST(a_trusted_certificate_connects_and_links) {
    const CaFile ca;
    Wsserver server("tls", ca.path);
    testCaFile() = ca.path;
    {
        Client client(server.origin("https"));
        Connection &c = client.start();
        CHECK(live(server, client));
        CHECK(c.sendReport(client.session, R"({"type":"report"})"));
        CHECK(server.lines.wait(R"(text {"type":"report"})"));
        CHECK(server.did(doneLink(other, "456")));
        const std::uint64_t id = c.startLink();
        CHECK(client.said.wait("show "));
        CHECK(client.said.wait("done "));
        CHECK(c.accept(id).empty());
        CHECK(server.lines.soon("dial Bearer " + other));
        CHECK(server.lines.soon("remove Bearer " + token));
        CHECK(live(server, client));
        client.stop();
        CHECK(server.lines.wait("closed 1001"));
    }
    const std::size_t dials = server.lines.count("dial");
    {
        // The certificate is not for this name.
        Client client("https://localhost:" + server.port);
        client.start();
        CHECK(client.said.wait(status(S::Waiting) + "The server's certificate"));
        CHECK(server.lines.count("dial") == dials);
    }
    testCaFile().clear();
}

TEST(no_wss_connects_nothing) {
    static const char *const without[] = {"http", "https", "ws", nullptr};
    static const char *const with[] = {"https", "wss", nullptr};
    CHECK(!curlProblem(without).empty());
    CHECK(curlProblem(with).empty());
    CHECK(!curlProblem(with, 0).empty()); // name lookups would hold up stop
    CHECK(curlProblem(with, CURL_VERSION_ASYNCHDNS).empty());
    CHECK(curlProblem().empty()); // the installed one
    Wsserver server;
    Client client(server.origin());
    client.config.protocols = without;
    Connection &c = client.start();
    CHECK(client.said.wait(status(S::Unsupported)));
    CHECK(c.startLink() == 0);
    CHECK(!server.lines.wait("dial", 300ms));
}

// curl before 8.14, as OBS ships on Windows, answers a control ping by itself and
// tells nobody, and cannot put fragments together. The hub sends neither.
static bool oldCurl() { return curl_version_info(CURLVERSION_NOW)->version_num < 0x080e00; }

TEST(silence_drops_the_connection) {
    Wsserver server;
    Timing t = quick();
    t.idle = 600ms;
    Client client(server.origin(), token, t);
    client.start();
    CHECK(live(server, client));
    for (int i = 0; i < 4; ++i) { // any frame keeps it up
        std::this_thread::sleep_for(300ms);
        CHECK(server.did(oldCurl() ? "ping" : "wsping"));
    }
    CHECK(client.said.count("closed") == 0);
    CHECK(client.said.wait("closed 1", 3s));
    CHECK(server.lines.wait("open"));
}

TEST(a_server_that_never_answers_the_dial) {
    Wsserver server;
    CHECK(server.did("hang"));
    Timing t = quick();
    t.dial = 400ms;
    Client client(server.origin(), token, t);
    client.start();
    CHECK(server.lines.wait("dial "));
    CHECK(client.said.wait(status(S::Waiting)));
    CHECK(server.lines.wait("dial "));
    client.stop(); // while the second waits
}

TEST(fragments_are_put_together) {
    if (oldCurl()) return;
    Wsserver server;
    Client client(server.origin());
    client.start();
    CHECK(server.lines.wait("text {\"type\":\"hello\""));
    CHECK(server.did("fragments"));
    CHECK(client.said.wait("live 1"));
    CHECK(server.lines.wait("wspong between"));
    CHECK(server.did("ping"));
    CHECK(server.lines.wait("text {\"type\":\"pong\"}"));
    CHECK(client.said.count("closed") == 0);
}

TEST(the_biggest_message_is_read) {
    Wsserver server;
    Client client(server.origin());
    client.start();
    CHECK(server.lines.wait("text {\"type\":\"hello\""));
    CHECK(server.did("bytes 262144"));
    CHECK(client.said.wait("live 1"));
}

TEST(oversize_closes) {
    for (const char *command : {"bytes 262145", "fragbytes"}) {
        Wsserver server;
        Client client(server.origin());
        client.start();
        CHECK(live(server, client));
        server.tell(command);
        CHECK(client.said.wait("closed 1"));
        CHECK(client.said.wait(status(S::Waiting) + "The server and this plugin"));
        CHECK(server.lines.wait("open"));
    }
}

TEST(binary_closes) {
    Wsserver server;
    Client client(server.origin());
    client.start();
    CHECK(live(server, client));
    CHECK(server.did("binary"));
    CHECK(client.said.wait("closed 1"));
    CHECK(server.lines.wait("closed 1003"));
    CHECK(server.lines.wait("open"));
}

TEST(stop_says_goodbye) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    client.stop();
    CHECK(server.lines.wait("closed 1001"));
    CHECK(!c.sendReport(client.session, "{}"));
    CHECK(c.startLink() == 0);
    const std::size_t before = client.said.size();
    std::this_thread::sleep_for(200ms);
    CHECK(client.said.size() == before);
}

#ifndef _WIN32
// Full is a listener whose queue is full, so a connect to it hangs.
struct Full {
    int listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    std::vector<int> held;
    int port = 0;
    Full() {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t n = sizeof a;
        if (::bind(listener, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || ::listen(listener, 0) != 0 ||
            ::getsockname(listener, reinterpret_cast<sockaddr *>(&a), &n) != 0)
            std::abort();
        port = ntohs(a.sin_port);
        for (int i = 0; i < 4; ++i) {
            held.push_back(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0));
            (void)::connect(held.back(), reinterpret_cast<sockaddr *>(&a), sizeof a);
        }
    }
    Full(const Full &) = delete;
    Full &operator=(const Full &) = delete;
    ~Full() {
        for (const int fd : held) ::close(fd);
        ::close(listener);
    }
};
#endif

TEST(stop_during_a_connect_that_hangs) {
    std::vector<std::string> origins{"https://192.0.2.1"};
#ifndef _WIN32 // which turns away what a full queue cannot hold
    const Full full;
    origins.push_back("http://127.0.0.1:" + std::to_string(full.port));
#endif
    for (const std::string &origin : origins) {
        Client client(origin);
        Connection &c = client.start();
        CHECK(client.said.wait(status(S::Connecting)));
        CHECK(c.startLink() != 0);
        std::this_thread::sleep_for(300ms);
        client.stop();
    }
}

TEST(stop_at_once) {
    for (int i = 0; i < 20; ++i) {
        Wsserver server;
        Client client(server.origin());
        client.start();
        std::this_thread::sleep_for(std::chrono::milliseconds(i));
        client.stop();
    }
}

TEST(sends_from_many_threads) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    std::atomic<bool> go{true};
    std::vector<std::thread> threads;
    for (int i = 0; i < 3; ++i)
        threads.emplace_back([&] {
            while (go) {
                (void)c.sendReport(client.session, R"({"type":"report"})");
                (void)c.sendEvent(client.session, R"({"type":"event"})");
                (void)c.sendResult(client.session, R"({"type":"result"})");
                c.setPaused(!go);
                (void)c.info();
                std::this_thread::sleep_for(1ms);
            }
        });
    for (int i = 0; i < 5; ++i) {
        CHECK(server.did("drop"));
        CHECK(live(server, client));
    }
    client.stop(); // while they still send
    go = false;
    for (std::thread &t : threads) t.join();
}

TEST(link_round_trip_accepted) {
    Wsserver server;
    Client client(server.origin(), "");
    Connection &c = client.start();
    CHECK(client.said.wait(status(S::Off)));
    const std::uint64_t id = c.startLink();
    CHECK(client.said.wait("show ") == "show " + std::to_string(id) + " ABCD2345 https://pages.example/obs-link?t=page pages.example");
    CHECK(server.lines.wait("poll ") == R"(poll application/json {"device":"device-secret"})");
    CHECK(server.did(doneLink(token, "123")));
    CHECK(client.said.wait("done ") == "done " + std::to_string(id) + " 123 linked_one");
    CHECK(!client.keepsToken()); // not kept yet
    CHECK(c.info().channelId.empty());
    CHECK(!server.lines.wait("dial", 300ms));
    CHECK(!c.accept(id + 1).empty());
    CHECK(c.accept(id).empty());
    CHECK(loadSecret(client.config.secretFile).secret.token == token);
    CHECK(c.info().channelId == "123" && c.info().login == "linked_one");
    CHECK(server.lines.wait("dial ") == "dial Bearer " + token);
    CHECK(!c.accept(id).empty());
    c.discard(id); // too late
    CHECK(!server.lines.wait("remove", 300ms));
}

TEST(link_discarded) {
    Wsserver server;
    Client client(server.origin(), "");
    Connection &c = client.start();
    const std::uint64_t id = c.startLink();
    CHECK(server.did(doneLink(token, "123")));
    CHECK(client.said.wait("done "));
    CHECK(server.did("remove 503"));
    c.discard(id);
    CHECK(server.lines.wait("remove ") == "remove Bearer " + token);
    CHECK(server.did("remove 204"));
    CHECK(server.lines.wait("remove ") == "remove Bearer " + token); // tried again
    CHECK(!client.keepsToken());
    CHECK(!c.accept(id).empty());
    CHECK(server.lines.count("dial") == 0);
}

TEST(no_new_dial_while_a_link_waits) {
    Wsserver server;
    Client client(server.origin(), other);
    Connection &c = client.start();
    CHECK(live(server, client));
    CHECK(server.did(doneLink(token, "123")));
    const std::uint64_t id = c.startLink();
    CHECK(client.said.wait("done "));
    CHECK(server.did("drop"));
    CHECK(client.said.wait("closed "));
    CHECK(!server.lines.wait("dial", 700ms));
    c.discard(id);
    CHECK(server.lines.wait("dial ") == "dial Bearer " + other); // back to what it had
}

TEST(accepting_another_channel_drops_the_first) {
    Wsserver server;
    Client client(server.origin(), other);
    Connection &c = client.start();
    CHECK(live(server, client));
    CHECK(server.did(doneLink(token, "123")));
    const std::uint64_t id = c.startLink();
    CHECK(client.said.wait("done "));
    CHECK(client.said.count("closed") == 0);
    CHECK(c.accept(id).empty());
    CHECK(client.said.wait("closed 1"));
    CHECK(server.lines.soon("dial Bearer " + token));
    CHECK(server.lines.soon("remove Bearer " + other)); // the replaced one
    CHECK(server.lines.count("remove") == 1);
}

TEST(accepting_the_same_channel_revokes_nothing) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    const std::string again = "cobs_123_" + std::string(26, 'B');
    CHECK(server.did(doneLink(again, "123")));
    const std::uint64_t id = c.startLink();
    CHECK(client.said.wait("done "));
    CHECK(c.accept(id).empty());
    CHECK(server.lines.soon("dial Bearer " + again));
    std::this_thread::sleep_for(200ms);
    CHECK(server.lines.count("remove") == 0);
}

#ifndef _WIN32
// A signal holds the network thread, so that two answers come in one turn.
static std::atomic<pthread_t> networkThread;
static void holdThread(int) {
    timespec t{0, 700'000'000};
    ::nanosleep(&t, nullptr);
}

TEST(a_token_is_revoked_where_it_was_made) {
    struct sigaction action{};
    action.sa_handler = holdThread;
    ::sigaction(SIGUSR1, &action, nullptr);
    Wsserver server, second;
    CHECK(server.did("shut"));
    CHECK(server.did("status 503"));
    CHECK(server.did(doneLink(token, "123")));
    Timing t = quick();
    t.dial = 10s;
    Client client(server.origin(), other, t);
    std::atomic<bool> moved{false};
    client.onStatus = [&](S s) {
        networkThread = ::pthread_self();
        if (s == S::Waiting && !moved.exchange(true)) CHECK(client.connection->setServer(second.origin()).empty());
    };
    Connection &c = client.start();
    CHECK(server.lines.soon("dial"));
    CHECK(c.startLink() != 0);
    CHECK(server.lines.soon("poll")); // the dial was sent first, and still waits
    const pthread_t thread = networkThread;
    ::pthread_kill(thread, SIGUSR1);
    server.tell("open"); // both are answered while the thread is held
    CHECK(server.lines.soon("remove Bearer " + token));
    std::this_thread::sleep_for(200ms);
    CHECK(moved);
    CHECK(second.lines.count("remove") == 0);
    CHECK(client.said.count("done") == 0);
    client.stop();
    ::signal(SIGUSR1, SIG_DFL);
}
#endif

TEST(no_command_after_the_session_is_ended) {
    for (const bool forget : {true, false}) {
        Wsserver server, second;
        Client client(server.origin());
        client.onCommand = [&] {
            std::this_thread::sleep_for(400ms); // the second command comes
            if (forget) CHECK(client.connection->forget().empty());
            else CHECK(client.connection->setServer(second.origin()).empty());
        };
        client.start();
        CHECK(live(server, client));
        server.tell(R"(text {"type":"command","id":"c1","command":{"op":"mute"}})");
        server.tell(R"(text {"type":"command","id":"c2","command":{"op":"mute"}})");
        CHECK(client.said.wait("closed 1"));
        CHECK(client.said.count("command") == 1);
    }
}

// As when the process was stopped.
TEST(a_command_read_late_came_earlier) {
    Wsserver server;
    Client client(server.origin());
    std::atomic<Clock::duration> age{0s};
    std::atomic<bool> hold{false};
    client.onCame = [&](Clock::duration a) { age = a; };
    client.onCommand = [&] {
        if (hold.exchange(false)) std::this_thread::sleep_for(1500ms); // the next one comes
    };
    client.start();
    CHECK(live(server, client));
    const std::string mute = R"(text {"type":"command","id":"c1","command":{"op":"mute"}})";
    // Nothing comes for longer than one look, and then it is new. A busy
    // computer may hold the thread up, so one of five will do.
    bool fresh = false;
    for (int i = 0; i < 5 && !fresh; ++i) {
        std::this_thread::sleep_for(1200ms);
        CHECK(server.did(mute) && client.said.wait("command c1"));
        fresh = age.load() < 100ms;
    }
    CHECK(fresh);
    hold = true;
    CHECK(server.did(mute) && client.said.wait("command c1"));
    CHECK(server.did(mute) && client.said.wait("command c1"));
    CHECK(age.load() >= 1400ms);
}

TEST(a_sleep_ends_the_session) {
    Wsserver server;
    Client client(server.origin());
    std::atomic<std::chrono::nanoseconds> asleep{5s};
    client.config.clocks = [&] { return ClockPair{100s, 100s + asleep.load()}; };
    client.onCommand = [&] {
        std::this_thread::sleep_for(400ms); // the second command comes
        asleep = 9s;
    };
    client.start();
    CHECK(live(server, client));
    asleep = 5s + 200ms; // no sleep
    std::this_thread::sleep_for(700ms);
    CHECK(client.said.count("closed") == 0);
    server.tell(R"(text {"type":"command","id":"c1","command":{"op":"mute"}})");
    server.tell(R"(text {"type":"command","id":"c2","command":{"op":"mute"}})");
    CHECK(client.said.wait("closed 1"));
    CHECK(client.said.count("command") == 1 && client.said.count("refused") == 0);
    // It connects again, and a sleep ends that one with nothing to read.
    CHECK(live(server, client));
    asleep = 20s;
    CHECK(client.said.wait("closed 2", 2s));
}

TEST(cancel_during_a_poll_revokes) {
    Wsserver server;
    CHECK(server.did(doneLink(token, "123")));
    Client client(server.origin(), "");
    Connection &c = client.start();
    CHECK(c.startLink() != 0);
    CHECK(client.said.wait("show "));
    server.tell("shut");
    CHECK(server.lines.soon("poll"));
    c.cancelLink();
    std::this_thread::sleep_for(100ms); // the thread takes the cancel in
    server.tell("open");
    CHECK(server.lines.soon("remove Bearer " + token));
    CHECK(client.said.count("done") == 0);
}

TEST(cancel_during_a_poll_then_stop_revokes) {
    Wsserver server;
    CHECK(server.did(doneLink(token, "123")));
    Timing t = quick();
    t.grace = 1700ms; // a busy machine, and still under stop's 2 s
    Client client(server.origin(), "", t);
    Connection &c = client.start();
    CHECK(c.startLink() != 0);
    CHECK(client.said.wait("show "));
    server.tell("shut");
    CHECK(server.lines.soon("poll"));
    c.cancelLink();
    std::this_thread::sleep_for(100ms);
    std::thread opener([&] {
        std::this_thread::sleep_for(150ms); // stop is waiting by now
        server.tell("open");
    });
    client.stop();
    CHECK(server.lines.soon("remove Bearer " + token));
    opener.join();
    CHECK(client.said.count("done") == 0);
}

TEST(a_callback_that_throws_ends_the_connection) {
    Wsserver server;
    CHECK(server.did(doneLink(token, "123")));
    Client client(server.origin(), "");
    client.onLinkDone = [](std::uint64_t) { throw std::runtime_error("test"); };
    Connection &c = client.start();
    const std::uint64_t id = c.startLink();
    CHECK(client.said.soon(status(S::Unsupported)));
    CHECK(client.said.soon("failed " + std::to_string(id) + " "));
    CHECK(client.said.count("failed") == 1);
    CHECK(c.startLink() == 0);
    CHECK(!c.accept(id).empty());
    CHECK(server.lines.soon("remove Bearer " + token));
    CHECK(!client.keepsToken());
}

TEST(a_break_fails_the_link_in_progress) {
    Wsserver server;
    Client client(server.origin());
    client.onCommand = [] { throw std::runtime_error("test"); };
    Connection &c = client.start();
    CHECK(live(server, client));
    const std::uint64_t id = c.startLink();
    CHECK(client.said.wait("show ")); // the streamer is at the browser
    CHECK(server.did(R"(text {"type":"command","id":"c1","command":{"op":"mute"}})"));
    CHECK(client.said.wait("failed ") == "failed " + std::to_string(id) + " The connection stopped after an error. Restart OBS.");
}

TEST(a_break_without_a_link_fails_none) {
    Wsserver server;
    Client client(server.origin());
    client.onCommand = [] { throw std::runtime_error("test"); };
    client.start();
    CHECK(live(server, client));
    CHECK(server.did(R"(text {"type":"command","id":"c1","command":{"op":"mute"}})"));
    CHECK(client.said.wait(status(S::Unsupported)));
    CHECK(!client.said.wait("failed", 200ms));
}

#ifndef _WIN32 // which has no limit to set here
TEST(a_thread_that_cannot_be_made_is_told) {
    Wsserver server;
    Client client(server.origin());
    Connection c(client.config, {});
    rlimit before{};
    CHECK(::getrlimit(RLIMIT_NPROC, &before) == 0);
    const rlimit none{0, before.rlim_max};
    CHECK(::setrlimit(RLIMIT_NPROC, &none) == 0);
    std::string error;
    bool threw = false;
    try {
        error = c.start();
    } catch (const std::exception &) {
        threw = true;
    }
    CHECK(::setrlimit(RLIMIT_NPROC, &before) == 0);
    CHECK(!threw && (error.find("Restart OBS") != std::string::npos || ::geteuid() == 0)); // root has no limit
    if (::geteuid() != 0) CHECK(c.startLink() == 0);
    CHECK(c.start().empty()); // and it may be tried again
    CHECK(server.lines.wait("dial "));
}
#endif

static std::string unrevoked(const Wsserver &server) {
    return "unrevoked 127.0.0.1:" + server.port +
           " may still hold a connection that OBS no longer uses. Remove the connection on Charmy's OBS page.";
}

TEST(a_revoking_given_up_is_told) {
    Wsserver server;
    CHECK(server.did("remove 503"));
    Timing t = quick();
    t.revoke = 20ms;
    Client client(server.origin(), token, t);
    Connection &c = client.start();
    CHECK(live(server, client));
    CHECK(c.forget().empty());
    CHECK(client.said.wait("unrevoked") == unrevoked(server));
    CHECK(server.lines.soon("remove", 5)); // the server's lines come on their own way
    client.stop();
    CHECK(server.lines.count("remove") == 5);
    CHECK(client.said.count("unrevoked") == 1);
}

TEST(a_revoking_refused_is_told) {
    Wsserver server;
    CHECK(server.did("remove 404"));
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(c.forget().empty());
    CHECK(client.said.wait("unrevoked") == unrevoked(server));
    CHECK(server.lines.soon("remove"));
    client.stop();
    CHECK(server.lines.count("remove") == 1);
}

TEST(a_token_already_gone_is_not_told) {
    Wsserver server;
    CHECK(server.did("remove 401"));
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(c.forget().empty());
    CHECK(server.lines.soon("remove"));
    CHECK(!client.said.wait("unrevoked", 300ms));
    client.stop();
    CHECK(client.said.count("unrevoked") == 0);
}

TEST(a_revoking_that_stop_cuts_short_is_told) {
    Wsserver server;
    CHECK(server.did("hang"));
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(c.forget().empty());
    CHECK(server.lines.soon("remove"));
    CHECK(client.said.count("unrevoked") == 0);
    client.stop();
    CHECK(client.said.wait("unrevoked") == unrevoked(server));
    c.stop(); // and once only
    CHECK(client.said.count("unrevoked") == 1);
}

TEST(a_forget_that_cannot_be_saved_still_forgets) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    platform::lockFolder(client.folder);
    CHECK(c.forget().empty()); // the file itself can be written
    CHECK(!client.keepsToken());
    CHECK(c.info().channelId.empty());
    CHECK(server.lines.soon("remove Bearer " + token));
    platform::lockFolder(client.folder, false);
}

TEST(a_forget_that_changes_no_file_still_disconnects) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    fs::permissions(client.config.secretFile, fs::perms::owner_read);
    platform::lockFolder(client.folder);
    CHECK(!c.setServer("https://ch.army").empty()); // this one changes nothing
    CHECK(c.info().server == server.origin() && c.info().channelId == "123");
    CHECK(c.sendResult(client.session, R"({"type":"result"})"));
    const std::string error = c.forget();
    CHECK(error.find("saved copy remains on this computer") != std::string::npos);
    CHECK(error.find("OBS page") != std::string::npos && error.find(letters) == std::string::npos);
    CHECK(c.info().server == server.origin() && c.info().channelId.empty());
    CHECK(!c.sendResult(client.session, R"({"type":"result"})"));
    CHECK(client.said.wait("closed 1"));
    CHECK(client.said.wait(status(S::Off)));
    CHECK(server.lines.soon("remove Bearer " + token));
    platform::lockFolder(client.folder, false);
    std::this_thread::sleep_for(400ms);
    CHECK(server.lines.count("dial") == 1); // not again
}

TEST(no_command_after_accept) {
    Wsserver server;
    Client client(server.origin(), other);
    std::atomic<std::uint64_t> link{0};
    client.onCommand = [&] {
        std::this_thread::sleep_for(400ms); // the second command comes
        CHECK(client.connection->accept(link).empty());
    };
    Connection &c = client.start();
    CHECK(live(server, client));
    CHECK(server.did(doneLink(token, "123")));
    link = c.startLink();
    CHECK(client.said.wait("done "));
    server.tell(R"(text {"type":"command","id":"c1","command":{"op":"mute"}})");
    server.tell(R"(text {"type":"command","id":"c2","command":{"op":"mute"}})");
    CHECK(client.said.wait("closed 1"));
    CHECK(server.lines.soon("dial Bearer " + token));
    CHECK(client.said.count("command") == 1);
}

TEST(accept_from_the_callback) {
    Wsserver server;
    Client client(server.origin(), "");
    client.onLinkDone = [&](std::uint64_t id) { CHECK(client.connection->accept(id).empty()); };
    Connection &c = client.start();
    CHECK(server.did(doneLink(token, "123")));
    CHECK(c.startLink() != 0);
    CHECK(server.lines.wait("dial ") == "dial Bearer " + token);
}

TEST(an_accept_that_cannot_be_saved_still_waits) {
    Wsserver server;
    Client client(server.origin(), "");
    Connection &c = client.start();
    CHECK(server.did(doneLink(token, "123")));
    const std::uint64_t id = c.startLink();
    CHECK(client.said.wait("done "));
    platform::lockFolder(client.folder);
    const std::string error = c.accept(id);
    platform::lockFolder(client.folder, false);
    CHECK(!error.empty() && error.find(letters) == std::string::npos);
    CHECK(c.accept(id).empty());
}

TEST(expired_link) {
    Wsserver server;
    CHECK(server.did(R"(poll 410 {"error":"gone"})"));
    Client client(server.origin(), "");
    Connection &c = client.start();
    const std::uint64_t id = c.startLink();
    CHECK(client.said.wait("show "));
    CHECK(client.said.wait("failed ") ==
          "failed " + std::to_string(id) + " This link expired, was used, or was cancelled. Press Connect again.");
    std::this_thread::sleep_for(2500ms); // past the next poll, had there been one
    CHECK(server.lines.count("poll ") == 1);
}

TEST(mismatched_channel_is_refused_and_revoked) {
    Wsserver server;
    CHECK(server.did(doneLink(token, "999")));
    Client client(server.origin(), "");
    Connection &c = client.start();
    CHECK(c.startLink() != 0);
    CHECK(client.said.wait("failed "));
    CHECK(server.lines.wait("remove ") == "remove Bearer " + token);
    CHECK(client.said.count("done") == 0);
}

TEST(stop_revokes_a_link_nobody_accepted) {
    Wsserver server;
    Client client(server.origin(), "");
    Connection &c = client.start();
    CHECK(server.did(doneLink(token, "123")));
    CHECK(c.startLink() != 0);
    CHECK(client.said.wait("done "));
    client.stop();
    CHECK(server.lines.wait("remove ") == "remove Bearer " + token);
    CHECK(!client.keepsToken());
}

TEST(a_stop_is_quick_when_revoking_hangs) {
    Wsserver server;
    Client client(server.origin(), "");
    Connection &c = client.start();
    CHECK(server.did(doneLink(token, "123")));
    CHECK(c.startLink() != 0);
    CHECK(client.said.wait("done "));
    CHECK(server.did("hang"));
    client.stop();
}

TEST(cancel_and_start_again) {
    Wsserver server;
    Client client(server.origin(), "");
    Connection &c = client.start();
    const std::uint64_t first = c.startLink();
    CHECK(client.said.wait("show " + std::to_string(first)));
    c.cancelLink();
    CHECK(!server.lines.wait("poll", 2500ms));
    const std::uint64_t second = c.startLink();
    CHECK(second != first);
    CHECK(client.said.wait("show " + std::to_string(second)));
    CHECK(client.said.count("failed") == 0);
}

TEST(forget_revokes_and_keeps_the_server) {
    Wsserver server;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    CHECK(c.forget().empty());
    CHECK(client.said.wait("closed 1"));
    CHECK(client.said.wait(status(S::Off)));
    CHECK(server.lines.wait("remove ") == "remove Bearer " + token);
    CHECK(!client.keepsToken());
    CHECK(c.info().server == server.origin() && c.info().channelId.empty());
    CHECK(!server.lines.wait("dial", 500ms));
}

TEST(another_server_forgets_the_token) {
    Wsserver server, second;
    Client client(server.origin());
    Connection &c = client.start();
    CHECK(live(server, client));
    CHECK(!c.setServer("http://ch.army").empty());
    CHECK(c.setServer("http://127.0.0.1:" + server.port).empty()); // the same
    CHECK(c.info().channelId == "123");
    CHECK(c.setServer(second.origin()).empty());
    CHECK(client.said.wait("closed 1"));
    CHECK(client.said.wait(status(S::Off)));
    CHECK(c.info().server == second.origin() && c.info().channelId.empty());
    CHECK(!client.keepsToken());
    CHECK(!second.lines.wait("dial", 300ms));
    CHECK(server.lines.soon("remove Bearer " + token)); // at its own server
    CHECK(second.lines.count("remove") == 0);
    CHECK(c.startLink() != 0);
    CHECK(second.lines.wait("start"));
}

#ifndef _WIN32
TEST(a_file_others_can_read_is_not_used) {
    Wsserver server;
    Client client(server.origin());
    ::chmod(client.config.secretFile.c_str(), 0644);
    Connection c(client.config, {});
    CHECK(!c.start().empty());
    CHECK(c.info().channelId.empty());
    CHECK(!server.lines.wait("dial", 300ms));
}
#endif
