// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/linkflow.h"

#include "core/json.h"
#include "core/server.h"

#include <algorithm>
#include <utility>

namespace charmy {

namespace {

constexpr json::Limits kLimits{std::size_t{16} << 10, 4};
constexpr std::string_view kPrefix = "cobs_";
constexpr std::size_t kSecret = 26;

bool digit(char c) { return c >= '0' && c <= '9'; }

std::string text(const json::Value &from, std::string_view key) {
    const json::Value *v = from.find(key);
    const std::string *s = v ? v->string() : nullptr;
    return s ? *s : std::string();
}

bool usableCode(std::string_view s) {
    return s.size() >= 4 && s.size() <= 16 && std::all_of(s.begin(), s.end(), [](char c) {
        return digit(c) || (c >= 'A' && c <= 'Z');
    });
}

bool usableDevice(std::string_view s) {
    return !s.empty() && s.size() <= 256 && std::all_of(s.begin(), s.end(), [](char c) { return c > 0x20 && c < 0x7F; });
}

} // namespace

std::string tokenChannel(std::string_view token) {
    if (!token.starts_with(kPrefix)) return {};
    token.remove_prefix(kPrefix.size());
    const std::size_t end = token.find('_');
    if (end == std::string_view::npos || end == 0 || end > 20 || token[0] == '0') return {};
    const std::string_view id = token.substr(0, end);
    const std::string_view secret = token.substr(end + 1);
    if (!std::all_of(id.begin(), id.end(), digit) || secret.size() != kSecret) return {};
    if (!std::all_of(secret.begin(), secret.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= '2' && c <= '7'); }))
        return {};
    return std::string(id);
}

bool usableLogin(std::string_view login) {
    return !login.empty() && login.size() <= 25 && std::all_of(login.begin(), login.end(), [](char c) {
        return digit(c) || (c >= 'a' && c <= 'z') || c == '_';
    });
}

LinkFlow::Ask LinkFlow::ask(Time now) {
    if (state_ == State::New) {
        state_ = State::Starting;
        return Ask::Start;
    }
    if (state_ == State::Waiting && now >= nextPoll_ && now < ends_) {
        state_ = State::Polling;
        return Ask::Poll;
    }
    return Ask::Nothing;
}

std::string LinkFlow::pollBody() const {
    json::Object body;
    body.push_back({"device", device_});
    return json::write(body);
}

LinkFlow::Outcome LinkFlow::answered(Time now, long status, std::string_view body) {
    if (state_ == State::Starting) return started(now, status, body);
    if (state_ == State::Polling) return polled(now, status, body);
    return {};
}

LinkFlow::Outcome LinkFlow::started(Time now, long status, std::string_view body) {
    if (status == 429) return fail("Too many tries. Wait 10 minutes, then press Connect again.");
    if (status == 503) return fail("The server is busy. Try again in a few minutes.");
    if (status == 0) return fail("The server could not be reached. Try again.");
    if (status != 200) return fail("The server could not start connecting. Check the server address.");

    const json::ParseResult parsed = json::parse(body, kLimits);
    const json::Value *interval = parsed.value.find("interval");
    const auto seconds = interval ? interval->integer() : std::nullopt;
    Outcome out;
    out.kind = Outcome::Kind::Show;
    out.code = text(parsed.value, "code");
    out.url = text(parsed.value, "url");
    device_ = text(parsed.value, "device");
    const auto host = linkPageHost(out.url, loopbackServer_);
    if (!seconds || !host || !usableCode(out.code) || !usableDevice(device_))
        return fail("The server did not answer as expected. Check the server address.");
    out.host = *host;
    interval_ = std::chrono::seconds(std::clamp<std::int64_t>(*seconds, 2, 30));
    nextPoll_ = now + interval_;
    ends_ = now + kLongest;
    state_ = State::Waiting;
    return out;
}

LinkFlow::Outcome LinkFlow::polled(Time now, long status, std::string_view body) {
    if (status == 202 || status == 0 || status == 429 || status >= 500) {
        nextPoll_ = std::min(now + interval_, ends_);
        state_ = State::Waiting;
        return {};
    }
    if (status == 410) return fail("This link expired, was used, or was cancelled. Press Connect again.");
    if (status != 200) return fail("The server stopped this link. Press Connect again.");

    const json::ParseResult parsed = json::parse(body, kLimits);
    Outcome out;
    out.result.token = text(parsed.value, "token");
    out.result.channelId = text(parsed.value, "channel_id");
    out.result.login = text(parsed.value, "channel");
    const std::string channel = tokenChannel(out.result.token);
    if (channel.empty() || channel != out.result.channelId || !usableLogin(out.result.login)) {
        Outcome bad = fail("The server did not answer as expected. Press Connect again.");
        if (!channel.empty()) bad.result.token = std::move(out.result.token);
        return bad;
    }
    out.kind = Outcome::Kind::Done;
    state_ = State::Over;
    return out;
}

LinkFlow::Outcome LinkFlow::expire(Time now) {
    if (state_ != State::Waiting || now < ends_) return {};
    return fail("This link expired. Press Connect again.");
}

std::optional<LinkFlow::Time> LinkFlow::next() const {
    if (state_ == State::New) return Time::min();
    if (state_ == State::Waiting) return std::min(nextPoll_, ends_);
    return std::nullopt;
}

LinkFlow::Outcome LinkFlow::fail(std::string why) {
    state_ = State::Over;
    Outcome out;
    out.kind = Outcome::Kind::Failed;
    out.text = std::move(why);
    return out;
}

} // namespace charmy
