// SPDX-License-Identifier: GPL-2.0-or-later
// Linking to a channel, without the network: what to ask and when, and what
// the answers mean. See CharmCrafterLite's tts/obs_link.go.
#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

namespace charmy {

// tokenChannel is the channel ID in a token, or "" when the token is not
// cobs_<Twitch user ID>_<26 base32 characters>.
std::string tokenChannel(std::string_view token);
bool usableLogin(std::string_view login);

struct LinkResult {
    std::string channelId;
    std::string login;
    std::string token;
};

// LinkFlow is one link, from its start to its end. One thread owns it.
class LinkFlow {
public:
    using Time = std::chrono::steady_clock::time_point;
    static constexpr std::chrono::seconds kLongest{10 * 60 + 30};

    enum class Ask { Nothing, Start, Poll };

    struct Outcome {
        enum class Kind { Nothing, Show, Done, Failed };
        Kind kind = Kind::Nothing;
        std::string code;  // Show
        std::string url;   // Show: holds a one-time secret, so it is only opened
        std::string host;  // Show: the URL's host
        LinkResult result; // Done, or on Failed only a token that must be revoked
        std::string text;  // Failed, for the streamer
    };

    // loopbackServer says the server asked is this computer (linkPageHost).
    explicit LinkFlow(bool loopbackServer = false) : loopbackServer_(loopbackServer) {}

    // ask is what to send now. After Start or Poll, nothing more is asked for
    // until answered is called.
    Ask ask(Time now);
    std::string pollBody() const;
    // answered takes an answer, with status 0 for none.
    Outcome answered(Time now, long status, std::string_view body);
    // expire ends a flow past its longest life with no poll in flight.
    Outcome expire(Time now);
    // next is when ask or expire has something, or nothing while an answer is
    // awaited or the flow is over.
    std::optional<Time> next() const;

private:
    enum class State { New, Starting, Waiting, Polling, Over };
    Outcome fail(std::string text);
    Outcome started(Time now, long status, std::string_view body);
    Outcome polled(Time now, long status, std::string_view body);

    bool loopbackServer_;
    State state_ = State::New;
    std::string device_;
    std::chrono::seconds interval_{3};
    Time nextPoll_{};
    Time ends_{};
};

} // namespace charmy
