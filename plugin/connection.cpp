// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/connection.h"

#include "core/arrival.h"
#include "core/backoff.h"
#include "core/frames.h"
#include "plugin/http.h"
#include "plugin/link.h"
#include "plugin/secret.h"

#include <curl/websockets.h>

#include <algorithm>
#include <array>
#include <exception>
#include <list>
#include <mutex>
#include <optional>
#include <random>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <bcrypt.h>
#else
#include <unistd.h>
#endif

namespace charmy {

namespace {

using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using Kind = Outbox::Kind;

constexpr int kMostTries = 5;  // at revoking one token
constexpr int kMostFaults = 4; // before the thread ends
constexpr int kMostReads = 64; // before the thread looks around again

constexpr const char *kBroken = "The connection stopped after an error. Restart OBS.";
constexpr const char *kNoThread = "The connection could not be started. Restart OBS.";
constexpr const char *kRemoveByHand = "Remove the connection on Charmy's OBS page.";

std::string makeInstanceId() {
    std::array<unsigned char, 16> raw{};
#ifdef _WIN32
    if (::BCryptGenRandom(nullptr, raw.data(), static_cast<ULONG>(raw.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return {};
#else
    if (::getentropy(raw.data(), raw.size()) != 0) return {};
#endif
    std::string out;
    for (const unsigned char b : raw) {
        out += "0123456789abcdef"[b >> 4];
        out += "0123456789abcdef"[b & 15];
    }
    return out;
}

std::size_t ignoreBody(char *, std::size_t size, std::size_t count, void *) { return size * count; }

// Removal is a token the server is told to revoke.
struct Removal {
    Server server;
    std::string token;
    int tries = 0;
    bool running = false;
    Time next{};
};

Ending endingFor(CURLcode code, long status) {
    switch (code) {
    case CURLE_PEER_FAILED_VERIFICATION:
    case CURLE_SSL_CACERT_BADFILE:
    case CURLE_SSL_ISSUER_ERROR: return Ending::Certificate;
    case CURLE_COULDNT_RESOLVE_HOST: return Ending::NoSuchHost;
    default: return endingForStatus(status);
    }
}

// WebSocket is one dial and the connection it makes.
struct WebSocket {
    CURLM *multi = nullptr; // while the handle is in it
    CURL *easy = nullptr;
    CurlList headers;
    curl_socket_t socket = CURL_SOCKET_BAD;
    bool open = false;
    bool live = false; // the hub's first ping has come
    bool helloPaused = false;
    std::uint64_t session = 0;
    Time dialEnds{};
    Time liveSince{};
    Time lastFrame{};
    Arrival arrival;
    std::chrono::nanoseconds asleep{}; // the computer, when it was dialed
    Reassembler in;
    std::string closing; // a close frame's payload
    std::string pinging; // a control ping's payload, while it comes
    std::optional<std::string> pong; // to answer it with
    std::string out;     // the frame being sent, from sent on
    unsigned outKind = CURLWS_TEXT;
    bool sending = false;
    std::size_t sent = 0;
    Time sendEnds{};
    bool blocked = false;    // the socket takes no more for now
    bool moreToRead = false; // the last read stopped before the end

    WebSocket() = default;
    WebSocket(const WebSocket &) = delete;
    WebSocket &operator=(const WebSocket &) = delete;
    ~WebSocket() {
        if (multi) curl_multi_remove_handle(multi, easy);
        if (easy) curl_easy_cleanup(easy);
    }

    // sayClose sends a close frame if that needs no waiting.
    void sayClose(unsigned code) {
        if (!open || sending) return;
        const char payload[2] = {static_cast<char>(code >> 8), static_cast<char>(code & 0xFF)};
        std::size_t n = 0;
        (void)curl_ws_send(easy, payload, sizeof payload, &n, 0, CURLWS_CLOSE);
    }
};

} // namespace

const std::string &instanceId() {
    static const std::string id = makeInstanceId();
    return id;
}

struct Connection::Impl {
    Impl(Config c, Callbacks cb) : config(std::move(c)), callbacks(std::move(cb)), jitter(std::random_device{}()) {
        static const CURLcode ready = curl_global_init(CURL_GLOBAL_DEFAULT);
        problem = ready == CURLE_OK ? curlProblem(config.protocols) : "libcurl could not be started.";
        server = parseServer(kDefaultServer).server;
        multi = ready == CURLE_OK ? curl_multi_init() : nullptr;
        if (!multi && problem.empty()) problem = "libcurl could not be started.";
#if LIBCURL_VERSION_NUM >= 0x081400
        if (multi) (void)curl_multi_setopt(multi, CURLMOPT_QUICK_EXIT, 1L);
#endif
        paused = config.paused;
    }
    ~Impl() {
        if (multi) curl_multi_cleanup(multi);
    }

    const Config config;
    const Callbacks callbacks;
    std::string problem; // why nothing can connect. Once running, the network thread alone changes it, under m
    CURLM *multi = nullptr; // the network thread's, but for curl_multi_wakeup

    // ops is held over each change a caller asks for, its file write included,
    // and is taken before m. The network thread takes it only when a callback
    // calls a method, and holds no lock then. stop does not hold it over the
    // join, so such a callback cannot lock up stop.
    std::mutex ops;
    std::thread thread; // guarded by ops, but for the join
    bool started = false; // guarded by ops
    std::mutex joining;

    mutable std::mutex m; // guards the rest of this block; never held over a callback, a write, or curl but its wakeup
    bool stopping = false;
    Secret secret;
    std::optional<Server> server;
    std::uint64_t generation = 0; // of secret and server
    bool paused = false;
    Outbox outbox;
    std::uint64_t liveSession = 0;
    enum class Phase { None, Running, Pending };
    Phase phase = Phase::None;
    std::uint64_t link = 0; // the latest link's ID
    bool linkStarts = false;
    LinkResult pending;
    std::optional<Server> pendingServer; // where pending was made
    std::vector<Removal> newRemovals;

    // The network thread's own.
    std::mt19937_64 jitter;
    std::unique_ptr<Http> http;
    std::unique_ptr<WebSocket> ws;
    std::shared_ptr<Link> linking;
    std::uint64_t linkingId = 0;
    std::vector<std::shared_ptr<Link>> parting; // cancelled, with a poll in flight
    std::list<Removal> removals;
    Secret mine;
    std::optional<Server> myServer;
    std::uint64_t myGeneration = 0;
    std::uint64_t lastSession = 0;
    std::optional<Backoff> backoff;
    Time nextDial{};
    bool held = false; // no new dial: a link awaits accept or discard

    void wakeLocked() {
        if (multi) (void)curl_multi_wakeup(multi);
    }

    // Changes, with ops held.

    bool over() {
        const std::lock_guard lock(m);
        return stopping;
    }

    // revokeLocked tells the server a token came from to revoke it.
    void revokeLocked(const std::optional<Server> &from, std::string token) {
        if (from && !token.empty()) newRemovals.push_back({*from, std::move(token)});
    }

    // endLinkLocked ends any link. A result that waits is revoked.
    void endLinkLocked() {
        if (phase == Phase::Pending) revokeLocked(pendingServer, std::move(pending.token));
        pending = {};
        pendingServer.reset();
        phase = Phase::None;
        linkStarts = false;
    }

    void installLocked(Secret next) {
        secret = std::move(next);
        server = parseServer(secret.origin).server;
        ++generation;
        liveSession = 0; // refuses sends at once
        outbox.clear();
        wakeLocked();
    }

    bool send(std::uint64_t session, Kind kind, std::string frame) {
        const std::lock_guard lock(m);
        if (stopping || session == 0 || session != liveSession) return false;
        if (paused && kind != Kind::Result) return false;
        if (!outbox.push(kind, std::move(frame))) return false;
        wakeLocked();
        return true;
    }

    std::string hello(bool isPaused) const {
        wire::Hello h;
        h.plugin = config.plugin;
        h.obs = config.obs;
        h.instance = instanceId();
        h.supports = config.supports;
        h.paused = isPaused;
        return wire::hello(h);
    }

    // The network thread.

    void status(State s, const std::string &text) {
        if (callbacks.status) callbacks.status(s, text);
    }

    void run() noexcept {
        bool told = !problem.empty();
        if (told) quietly([&] { status(State::Unsupported, problem); });
        const bool ready = quietly([&] {
            http = std::make_unique<Http>(multi, config.timing.request);
            backoff.emplace(config.timing.backoffLeast, config.timing.backoffMost);
        });
        if (!ready) broken();
        bool more = multi && ready;
        for (int faults = 0; more && faults < kMostFaults;) {
            if (quietly([&] { more = loop(told); })) continue;
            ++faults;
            broken();
            told = true;
        }
        // Every handle goes before the multi handle does.
        linking.reset();
        parting.clear();
        ws.reset();
        http.reset();
    }

    // quietly returns false when f threw, as a callback may.
    template <class F> static bool quietly(F f) noexcept {
        try {
            f();
            return true;
        } catch (...) {
            return false;
        }
    }

    // broken ends every connection and link for good. The thread goes on only
    // to revoke tokens.
    void broken() noexcept {
        std::uint64_t failed = 0;
        quietly([&] {
            const std::lock_guard lock(m);
            if (phase != Phase::None) failed = link;
            liveSession = 0;
            outbox.clear();
            endLinkLocked();
            problem = kBroken;
        });
        quietly([&] { closeWebSocket(); });
        quietly([&] { part(); });
        quietly([&] { status(State::Unsupported, problem); });
        if (failed != 0 && callbacks.linkFailed) quietly([&] { callbacks.linkFailed(failed, kBroken); });
    }

    // part cancels the link, and keeps it while a poll may still bring a token.
    void part() {
        if (!linking) return;
        linking->cancel();
        if (linking->polling()) parting.push_back(linking);
        linking.reset();
    }

    // loop is one turn. It returns false when stopping.
    bool loop(bool &told) {
        bool changed = false, starts = false, live = false;
        std::uint64_t id = 0;
        {
            const std::lock_guard lock(m);
            live = !stopping;
            if (live) {
                changed = generation != myGeneration;
                myGeneration = generation;
                if (changed) {
                    mine = secret;
                    myServer = server;
                }
                starts = std::exchange(linkStarts, false);
                id = link;
                held = phase == Phase::Pending;
                if (phase != Phase::Running || linkingId != link) part();
            } else {
                endLinkLocked();
            }
            for (Removal &r : newRemovals) removals.push_back(std::move(r));
            newRemovals.clear();
        }
        if (!live) {
            finish();
            return false;
        }
        if (changed) {
            closeWebSocket();
            backoff->reset();
            nextDial = Clock::now();
            told = !problem.empty();
        }
        if (starts) startLinking(id);
        drive();
        std::erase_if(parting, [](const auto &l) { return !l->polling(); });
        const Time now = Clock::now();
        if (linking) linking->step(now);
        revoke(now);
        if (problem.empty()) connect(now, told);
        wait();
        return true;
    }

    void drive() {
        int running = 0;
        (void)curl_multi_perform(multi, &running);
        int left = 0;
        while (const CURLMsg *msg = curl_multi_info_read(multi, &left)) {
            if (msg->msg != CURLMSG_DONE) continue;
            CURL *easy = msg->easy_handle;
            const CURLcode code = msg->data.result;
            if (http->finished(easy, code)) continue;
            if (ws && ws->easy == easy) dialed(code);
        }
    }

    void startLinking(std::uint64_t id) {
        if (!myServer) return;
        Link::Callbacks cb;
        cb.show = [this, id](const LinkFlow::Outcome &o) {
            if (current(id) && callbacks.linkShow) callbacks.linkShow(id, o.code, o.url, o.host);
        };
        cb.done = [this, id, from = *myServer](LinkResult result) {
            const std::string channelId = result.channelId, login = result.login;
            {
                const std::lock_guard lock(m);
                if (stopping || phase != Phase::Running || link != id) {
                    // Not the server in use now, which may be another.
                    revokeLocked(from, std::move(result.token));
                    return;
                }
                pending = std::move(result);
                pendingServer = from;
                phase = Phase::Pending;
            }
            held = true;
            if (callbacks.linkDone) callbacks.linkDone(id, channelId, login);
        };
        cb.failed = [this, id](const std::string &text) {
            {
                const std::lock_guard lock(m);
                if (phase != Phase::Running || link != id) return;
                phase = Phase::None;
            }
            if (callbacks.linkFailed) callbacks.linkFailed(id, text);
        };
        cb.unwanted = [this, from = *myServer](std::string token) { removals.push_back({from, std::move(token)}); };
        linking = std::make_shared<Link>(*http, *myServer, std::move(cb));
        linkingId = id;
    }

    bool current(std::uint64_t id) {
        const std::lock_guard lock(m);
        return phase == Phase::Running && link == id;
    }

    void revoke(Time now) {
        for (auto at = removals.begin(); at != removals.end();) {
            const auto r = at++;
            if (r->running || now < r->next) continue;
            ++r->tries;
            Http::Request request;
            request.method = "DELETE";
            request.path = "/api/obs/agent";
            request.bearer = r->token;
            r->running = true;
            const bool sent = http->start(r->server, request, [this, r](long answer, const std::string &) {
                const bool again = answer == 0 || answer == 429 || answer >= 500;
                if (again && r->tries < kMostTries) {
                    r->running = false;
                    r->next = Clock::now() + config.timing.revoke * r->tries;
                    return;
                }
                const bool gone = (answer >= 200 && answer < 300) || answer == 401;
                dropRemoval(r, gone);
            });
            if (!sent) dropRemoval(r, false);
        }
    }

    void dropRemoval(std::list<Removal>::iterator r, bool gone) {
        const std::string host = r->server.host();
        removals.erase(r);
        if (!gone) unrevoked(host);
    }

    // unrevoked tells of a token that may still hold.
    void unrevoked(const std::string &host) {
        if (callbacks.unrevoked) callbacks.unrevoked(host + " may still hold a connection that OBS no longer uses. " + kRemoveByHand);
    }

    // giveUp tells of every token left to revoke, once the thread has ended.
    void giveUp() noexcept {
        std::vector<Removal> left;
        {
            const std::lock_guard lock(m);
            left.swap(newRemovals);
        }
        for (const std::list<Removal> &old = removals; const Removal &r : old) quietly([&] { unrevoked(r.server.host()); });
        for (const Removal &r : left) quietly([&] { unrevoked(r.server.host()); });
        removals.clear();
    }

    void connect(Time now, bool &told) {
        if (!ws) {
            if (!mine.linked() || !myServer) {
                if (!std::exchange(told, true)) status(State::Off, "Not connected to a channel.");
                return;
            }
            if (held || now < nextDial) return;
            told = true;
            status(State::Connecting, "Connecting.");
            dial(now);
        }
        if (ws && (sleptSince() || (!ws->open && now >= ws->dialEnds))) lost(Ending::Lost);
        if (ws && ws->open) pump(now);
    }

    void dial(Time now) {
        ws = std::make_unique<WebSocket>();
        ws->dialEnds = now + config.timing.dial;
        ws->asleep = asleep();
        ws->easy = curl_easy_init();
        if (!ws->easy) return lost(Ending::Lost);
        bool ok = setUp(ws->easy, *myServer, true) && ws->headers.add("Authorization: Bearer " + mine.token);
        const auto set = [&](CURLoption option, auto value) { ok = curl_easy_setopt(ws->easy, option, value) == CURLE_OK && ok; };
        const std::string url = myServer->agentUrl();
        set(CURLOPT_URL, url.c_str());
        set(CURLOPT_CONNECT_ONLY, 2L);
        set(CURLOPT_HTTPHEADER, ws->headers.list);
        set(CURLOPT_WRITEFUNCTION, ignoreBody);
        // curl's own pong can sit unsent, and hides the ping. A curl before
        // 8.14 refuses the option, and keeps to its own.
#ifdef CURLWS_NOAUTOPONG
        (void)curl_easy_setopt(ws->easy, CURLOPT_WS_OPTIONS, static_cast<long>(CURLWS_NOAUTOPONG));
#endif
        if (!ok || curl_multi_add_handle(multi, ws->easy) != CURLM_OK) return lost(Ending::Lost);
        ws->multi = multi;
    }

    void dialed(CURLcode code) {
        if (ws->open) return; // a stray message about a connection that is up
        long answer = 0;
        curl_easy_getinfo(ws->easy, CURLINFO_RESPONSE_CODE, &answer);
        if (code != CURLE_OK || answer != 101) return lost(endingFor(code, answer));
        curl_easy_getinfo(ws->easy, CURLINFO_ACTIVESOCKET, &ws->socket);
        if (ws->socket == CURL_SOCKET_BAD) return lost(Ending::Lost);
        ws->open = true;
        ws->lastFrame = Clock::now();
        {
            const std::lock_guard lock(m);
            ws->helloPaused = paused;
        }
        setOut(hello(ws->helloPaused));
    }

    void setOut(std::string frame, unsigned kind = CURLWS_TEXT) {
        ws->out = std::move(frame);
        ws->outKind = kind;
        ws->sending = true;
        ws->sent = 0;
        ws->sendEnds = Clock::now() + config.timing.write;
    }

    // closeWebSocket ends the connection and forgets what waited on it.
    void closeWebSocket() {
        if (!ws) return;
        const std::uint64_t session = ws->live ? ws->session : 0;
        ws.reset();
        {
            const std::lock_guard lock(m);
            liveSession = 0;
            outbox.clear();
        }
        if (session != 0 && callbacks.closed) callbacks.closed(session);
    }

    void lost(Ending why) {
        const Time now = Clock::now();
        if (ws->live && now - ws->liveSince >= config.timing.stable) backoff->reset();
        closeWebSocket();
        if (takenAway(why) && callbacks.refused) callbacks.refused();
        const double random = std::uniform_real_distribution<double>(0, 1)(jitter);
        nextDial = now + (why == Ending::AlreadyConnected ? config.timing.busyWait : backoff->next(random));
        status(State::Waiting, statusText(why));
    }

    void pump(Time now) {
        if (!receive()) return;
        if (now - ws->lastFrame >= config.timing.idle) return lost(Ending::Lost);
        if (!transmit()) return;
        if (ws->sending && Clock::now() >= ws->sendEnds) lost(Ending::Lost);
    }

    // receive reads what has come. It returns false when the connection ended.
    bool receive() {
        std::array<char, 16384> buf;
        ws->moreToRead = false;
        for (int i = 0; i < kMostReads; ++i) {
            std::size_t n = 0;
            const curl_ws_frame *meta = nullptr;
            const Time began = Clock::now();
            const CURLcode code = curl_ws_recv(ws->easy, buf.data(), buf.size(), &n, &meta);
            if (code == CURLE_AGAIN) {
                ws->arrival.empty(began);
                return true;
            }
            if (code != CURLE_OK || !meta || meta->bytesleft < 0) {
                lost(Ending::Lost);
                return false;
            }
            if (!took(std::string_view(buf.data(), n), meta->flags, static_cast<std::size_t>(meta->bytesleft))) return false;
        }
        ws->moreToRead = true;
        return true;
    }

    bool end(unsigned code, Ending why) {
        ws->sayClose(code);
        lost(why);
        return false;
    }

    bool took(std::string_view chunk, int flags, std::size_t left) {
        if (left == 0) ws->lastFrame = Clock::now();
        if (flags & CURLWS_CLOSE) {
            if (ws->closing.size() + chunk.size() > 125) return end(1002, Ending::Protocol);
            ws->closing += chunk;
            if (left > 0) return true;
            int code = 0;
            if (ws->closing.size() >= 2)
                code = static_cast<unsigned char>(ws->closing[0]) << 8 | static_cast<unsigned char>(ws->closing[1]);
            return end(1000, endingForClose(code));
        }
        if (flags & CURLWS_PONG) return true;
        if (flags & CURLWS_PING) {
            if (ws->pinging.size() + chunk.size() > 125) return end(1002, Ending::Protocol);
            ws->pinging += chunk;
#ifdef CURLWS_NOAUTOPONG
            static const bool ours = curl_version_info(CURLVERSION_NOW)->version_num >= 0x080e00;
            if (left == 0 && ours) ws->pong = ws->pinging; // the latest alone
#endif
            if (left == 0) ws->pinging.clear();
            return true;
        }
        Reassembler::Kind kind = Reassembler::Kind::Untyped;
        if (flags & CURLWS_TEXT) kind = Reassembler::Kind::Text;
        else if (flags & CURLWS_BINARY) kind = Reassembler::Kind::Binary;
        switch (ws->in.add(kind, (flags & CURLWS_CONT) != 0, chunk, left)) {
        case Reassembler::Result::More: return true;
        case Reassembler::Result::Message: return message(ws->in.take());
        case Reassembler::Result::Binary: return end(1003, Ending::Protocol);
        case Reassembler::Result::TooBig: return end(1009, Ending::Protocol);
        case Reassembler::Result::Unreadable: return end(1002, Ending::Protocol);
        }
        return true;
    }

    // message acts on one whole message. One that is not wire v1 is dropped.
    bool message(const std::string &text) {
        const std::optional<wire::Incoming> in = wire::parse(text);
        if (!in) return true;
        switch (in->type) {
        case wire::Incoming::Type::Ignored: break;
        case wire::Incoming::Type::Ping:
            pinged();
            break;
        case wire::Incoming::Type::Command:
            if (sleptSince()) return end(1001, Ending::Lost);
            if (sessionHolds() && callbacks.command) callbacks.command(ws->session, *in, {ws->arrival.of(Clock::now()), ws->asleep});
            break;
        }
        return true;
    }

    std::chrono::nanoseconds asleep() const { return asleepFor(config.clocks); }

    // sleptSince tells whether the computer slept since the dial. What the
    // server sent before, or sends again now, is then of no known age.
    bool sleptSince() const { return slept(ws->asleep, asleep()); }

    // sessionHolds is false once the UI, or a callback earlier in this turn, has
    // ended the session.
    bool sessionHolds() {
        const std::lock_guard lock(m);
        return !stopping && generation == myGeneration && ws->live && liveSession == ws->session;
    }

    void pinged() {
        const bool first = !ws->live;
        {
            const std::lock_guard lock(m);
            if (stopping || generation != myGeneration) return; // about to be closed
            if (first) {
                ws->session = ++lastSession;
                liveSession = ws->session;
                outbox.clear();
                if (paused != ws->helloPaused) (void)tellPausedLocked();
            }
            (void)outbox.push(Kind::Pong, wire::pong());
        }
        if (!first) return;
        ws->live = true;
        ws->liveSince = Clock::now();
        status(State::Connected, "Connected.");
        if (callbacks.live) callbacks.live(ws->session);
    }

    bool tellPausedLocked() {
        return paused ? outbox.push(Kind::Paused, wire::paused()) : outbox.push(Kind::Hello, hello(false));
    }

    // transmit sends what the socket takes. It returns false when the
    // connection ended.
    bool transmit() {
        ws->blocked = false;
        for (;;) {
            if (!ws->sending && ws->pong) {
                setOut(std::move(*ws->pong), CURLWS_PONG);
                ws->pong.reset();
            }
            if (!ws->sending) {
                std::optional<std::string> next;
                if (ws->live) {
                    const std::lock_guard lock(m);
                    if (liveSession == ws->session) next = outbox.pop();
                }
                if (!next) return true;
                setOut(std::move(*next));
            }
            std::size_t n = 0;
            const CURLcode code = curl_ws_send(ws->easy, ws->out.data() + ws->sent, ws->out.size() - ws->sent, &n, 0, ws->outKind);
            if (code != CURLE_OK && code != CURLE_AGAIN) {
                lost(Ending::Lost);
                return false;
            }
            ws->sent += n;
            if (ws->sent >= ws->out.size() && code == CURLE_OK) {
                ws->out.clear();
                ws->sending = false;
                ws->sent = 0;
                continue;
            }
            if (code == CURLE_AGAIN || n == 0) {
                ws->blocked = true;
                return true;
            }
        }
    }

    void wait() {
        const Time now = Clock::now();
        Time until = now + std::chrono::seconds(60);
        const auto by = [&](Time t) { until = std::min(until, t); };
        if (linking)
            if (const auto t = linking->next()) by(*t);
        for (const Removal &r : removals)
            if (!r.running) by(r.next);
        curl_waitfd fd{};
        unsigned fds = 0;
        if (ws && ws->open) {
            by(ws->lastFrame + config.timing.idle);
            if (ws->live) by(now + Arrival::kLook); // no command comes before
            if (ws->sending) by(ws->sendEnds);
            if (ws->moreToRead) by(now);
            fd.fd = ws->socket;
            fd.events = static_cast<short>(CURL_WAIT_POLLIN | (ws->blocked ? CURL_WAIT_POLLOUT : 0));
            fds = 1;
        } else if (ws) {
            by(ws->dialEnds);
        } else if (problem.empty() && mine.linked() && !held) {
            by(nextDial);
        }
        poll(fds ? &fd : nullptr, fds, until - now);
    }

    void poll(curl_waitfd *fd, unsigned fds, Clock::duration span) {
        const auto ms = std::chrono::ceil<std::chrono::milliseconds>(span).count();
        (void)curl_multi_poll(multi, fd, fds, static_cast<int>(std::clamp<long long>(ms, 0, 60'000)), nullptr);
    }

    // finish closes the connection and gives the tokens nobody kept a moment to
    // be revoked. Only a poll in flight may still bring one.
    void finish() {
        if (ws) ws->sayClose(1001);
        closeWebSocket();
        part();
        const Time ends = Clock::now() + config.timing.grace;
        for (;;) {
            drive();
            {
                const std::lock_guard lock(m);
                for (Removal &r : newRemovals) removals.push_back(std::move(r));
                newRemovals.clear();
            }
            const Time now = Clock::now();
            std::erase_if(parting, [](const auto &l) { return !l->polling(); });
            if (now >= ends || (removals.empty() && parting.empty())) return;
            revoke(now);
            poll(nullptr, 0, std::min<Clock::duration>(ends - now, std::chrono::milliseconds(100)));
        }
    }
};

Connection::Connection(Config config, Callbacks callbacks)
    : impl_(std::make_unique<Impl>(std::move(config), std::move(callbacks))) {}

Connection::~Connection() { stop(); }

std::string Connection::start() {
    Impl &i = *impl_;
    const std::lock_guard ops(i.ops);
    if (i.started || i.over()) return {};
    SecretLoad load = loadSecret(i.config.secretFile);
    {
        const std::lock_guard lock(i.m);
        i.installLocked(std::move(load.secret));
    }
    try {
        i.thread = std::thread([&i] { i.run(); });
    } catch (const std::system_error &) {
        return load.error.empty() ? kNoThread : load.error + '\n' + kNoThread;
    }
    i.started = true;
    return load.error;
}

void Connection::stop() {
    Impl &i = *impl_;
    {
        const std::lock_guard ops(i.ops);
        const std::lock_guard lock(i.m);
        i.stopping = true;
        i.wakeLocked();
    }
    const std::lock_guard joining(i.joining);
    if (i.thread.joinable()) i.thread.join();
    i.giveUp();
}

Connection::Info Connection::info() const {
    const std::lock_guard lock(impl_->m);
    return {impl_->secret.origin, impl_->secret.channelId, impl_->secret.login};
}

std::string Connection::setServer(const std::string &text) {
    Impl &i = *impl_;
    const ServerResult parsed = parseServer(text);
    if (!parsed.server) return parsed.error;
    const std::lock_guard ops(i.ops);
    Secret next;
    next.origin = parsed.server->origin();
    {
        const std::lock_guard lock(i.m);
        if (i.stopping || i.secret.origin == next.origin) return {};
    }
    if (!saveSecret(i.config.secretFile, next).empty()) return "The server address could not be saved.";
    const std::lock_guard lock(i.m);
    i.endLinkLocked();
    i.revokeLocked(i.server, i.secret.token); // at the old server, so before the change
    i.installLocked(std::move(next));
    return {};
}

std::uint64_t Connection::startLink() {
    Impl &i = *impl_;
    const std::lock_guard ops(i.ops);
    const std::lock_guard lock(i.m);
    if (i.stopping || !i.started || !i.problem.empty()) return 0;
    i.endLinkLocked();
    i.phase = Impl::Phase::Running;
    i.linkStarts = true;
    i.wakeLocked();
    return ++i.link;
}

void Connection::cancelLink() {
    Impl &i = *impl_;
    const std::lock_guard ops(i.ops);
    const std::lock_guard lock(i.m);
    if (i.stopping) return;
    i.endLinkLocked();
    i.wakeLocked();
}

std::string Connection::accept(std::uint64_t link) {
    Impl &i = *impl_;
    const std::lock_guard ops(i.ops);
    Secret next;
    {
        const std::lock_guard lock(i.m);
        if (i.stopping || i.phase != Impl::Phase::Pending || i.link != link) return "This link is over. Press Connect again.";
        next = {i.pendingServer->origin(), i.pending.channelId, i.pending.login, i.pending.token};
    }
    if (!saveSecret(i.config.secretFile, next).empty()) return "The connection could not be saved.";
    const std::lock_guard lock(i.m);
    // For the same channel the server has replaced the old token already.
    if (i.secret.channelId != next.channelId) i.revokeLocked(i.server, i.secret.token);
    i.pending = {}; // kept now, so not revoked
    i.pendingServer.reset();
    i.phase = Impl::Phase::None;
    i.installLocked(std::move(next));
    return {};
}

void Connection::discard(std::uint64_t link) {
    Impl &i = *impl_;
    const std::lock_guard ops(i.ops);
    const std::lock_guard lock(i.m);
    if (i.stopping || i.phase != Impl::Phase::Pending || i.link != link) return;
    i.endLinkLocked();
    i.wakeLocked();
}

std::string Connection::forget() {
    Impl &i = *impl_;
    const std::lock_guard ops(i.ops);
    Secret next;
    {
        const std::lock_guard lock(i.m);
        if (i.stopping) return {};
        next = i.secret;
        next.forget();
        i.endLinkLocked();
        i.revokeLocked(i.server, i.secret.token);
        i.installLocked(next);
    }
    // Last, and whatever comes of it: a Disconnect must disconnect.
    if (!eraseSecret(i.config.secretFile, next).empty())
        return std::string("OBS is disconnected, but a saved copy remains on this computer. ") + kRemoveByHand;
    return {};
}

void Connection::setPaused(bool on) {
    Impl &i = *impl_;
    const std::lock_guard lock(i.m);
    if (i.paused == on) return;
    i.paused = on;
    if (i.stopping || i.liveSession == 0) return;
    (void)i.tellPausedLocked();
    i.wakeLocked();
}

bool Connection::sendReport(std::uint64_t session, std::string frame) {
    return impl_->send(session, Kind::Report, std::move(frame));
}

bool Connection::sendEvent(std::uint64_t session, std::string frame) {
    return impl_->send(session, Kind::Event, std::move(frame));
}

bool Connection::sendResult(std::uint64_t session, std::string frame) {
    return impl_->send(session, Kind::Result, std::move(frame));
}

} // namespace charmy
