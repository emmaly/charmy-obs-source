// SPDX-License-Identifier: GPL-2.0-or-later
// The connection to the server, and linking. One thread of its own does all
// the network work. It needs no running OBS.
#pragma once

#include "core/arrival.h"
#include "core/suspend.h"
#include "core/wire.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace charmy {

struct Timing {
    using Span = std::chrono::milliseconds;
    Span backoffLeast{1'000};
    Span backoffMost{60'000};
    Span busyWait{60'000}; // after 4009
    Span stable{60'000};   // connected this long, the back-off starts again
    Span idle{90'000};     // without a frame
    Span dial{20'000};     // connecting, and the answer to the upgrade
    Span write{30'000};    // one frame
    Span request{15'000};  // one HTTP request
    Span revoke{2'000};    // after a try at revoking, and as much more after each
    Span grace{1'000};     // for revoking at stop
};

// The window's duties:
//  - Bind the permissions to the linked channel (Permissions::bindChannel)
//    before accept, so nothing is reported under another channel's grants.
//  - When accept gives an error, bind back to the server and channel of info().
//  - Let no grant be edited from the bind until accept succeeds.
//  - No callback waits for the UI thread, which may be waiting in stop.
//  - The question that accept or discard answers says that, for the channel OBS
//    was connected to, discarding leaves it not connected.
class Connection {
public:
    enum class State { Off, Connecting, Connected, Waiting, Unsupported };

    // Every callback runs on the network thread, or on the one in stop for what
    // stop gives up, with no lock a method takes. None runs after stop has
    // returned. A callback must not wait for the UI thread, which may be
    // waiting in stop, and must not call stop. Any other method may be called
    // from one. A callback may be about something the UI thread
    // has just ended, so compare the ID. No callback is given the token.
    struct Callbacks {
        std::function<void(State, const std::string &text)> status;
        // live is when to send a fresh report. Nothing is kept from before.
        std::function<void(std::uint64_t session)> live;
        std::function<void(std::uint64_t session)> closed;
        std::function<void(std::uint64_t session, const wire::Incoming &, const Came &)> command;
        // linkShow gives the code to show, the URL to open (it holds a secret:
        // never show or log it), and the URL's host to show.
        std::function<void(std::uint64_t link, const std::string &code, const std::string &url, const std::string &host)> linkShow;
        // linkDone asks for accept or discard. No new dial is made until then.
        // The server has already replaced the channel's earlier token, so
        // discarding a link to the channel OBS was connected to leaves it not
        // connected. The question must say so.
        std::function<void(std::uint64_t link, const std::string &channelId, const std::string &login)> linkDone;
        std::function<void(std::uint64_t link, const std::string &text)> linkFailed;
        // unrevoked says that a token may still hold at its server: the tries
        // to revoke it were given up.
        std::function<void(const std::string &text)> unrevoked;
        // refused says that the server may have taken the connection away: 401
        // on a dial, or a 1008 close, with a session or without. It comes
        // after closed.
        std::function<void()> refused;
    };

    struct Config {
        std::filesystem::path secretFile; // in a folder that exists
        std::string plugin;               // its version
        std::string obs;                  // its version
        std::vector<std::string> supports;
        bool paused = false;
        Timing timing;
        std::function<ClockPair()> clocks = readClocks; // for tests
        const char *const *protocols = nullptr; // curl's, for tests
    };

    struct Info {
        std::string server;    // its origin
        std::string channelId; // empty when not linked
        std::string login;
    };

    Connection(Config config, Callbacks callbacks);
    Connection(const Connection &) = delete;
    Connection &operator=(const Connection &) = delete;
    ~Connection(); // stops

    // start reads the secret file and runs the thread, once. It returns an
    // error for the streamer, or "". With one about the file it runs all the
    // same. With one about the thread nothing connects, and start may be
    // called again.
    std::string start();
    // stop joins the thread within 2 seconds. After it, every method below does
    // nothing. A link nobody accepted is revoked, if the server answers in time.
    void stop();

    Info info() const;

    // setServer gives an error for the streamer, or "". Another server forgets
    // the token, which the old one is told to revoke, and ends any link.
    std::string setServer(const std::string &text);

    // startLink ends any earlier link, and gives the new one's ID, or 0 when
    // nothing can connect.
    std::uint64_t startLink();
    void cancelLink();
    // accept keeps the token and connects. It gives an error when it could not
    // be saved, and then the link still waits. See "The window's duties".
    std::string accept(std::uint64_t link);
    // discard tells the server to revoke the token.
    void discard(std::uint64_t link);
    // forget always ends the session, drops the token, and tells the server to
    // revoke it. An error says that the saved copy could not be erased. It is
    // the one place where memory and the file may then disagree: a Disconnect
    // must disconnect.
    std::string forget();

    // setPaused holds back reports and events from this moment, and tells the
    // server. After a resume, send a fresh report.
    void setPaused(bool on);

    // These return false when the session is over, paused holds it back, or too
    // much waits. A report takes the place of one that waits.
    [[nodiscard]] bool sendReport(std::uint64_t session, std::string frame);
    [[nodiscard]] bool sendEvent(std::uint64_t session, std::string frame);
    [[nodiscard]] bool sendResult(std::uint64_t session, std::string frame);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// instanceId is 128 random bits from the system, made once for each process,
// or "" when the system has none.
const std::string &instanceId();

} // namespace charmy
