// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/server.h"

#include <algorithm>
#include <utility>

namespace charmy {

namespace {

constexpr std::size_t kMostText = 512;
constexpr std::size_t kMostUrl = 2048;

bool digit(char c) { return c >= '0' && c <= '9'; }
bool alnum(char c) { return digit(c) || (c >= 'a' && c <= 'z'); }

std::string lower(std::string_view s) {
    std::string out(s);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

bool digits(std::string_view s) { return !s.empty() && std::all_of(s.begin(), s.end(), digit); }

// smallNumber reads up to 5 digits with no leading zero, or gives -1.
int smallNumber(std::string_view s) {
    if (!digits(s) || s.size() > 5 || (s.size() > 1 && s[0] == '0')) return -1;
    int n = 0;
    for (const char c : s) n = n * 10 + (c - '0');
    return n;
}

// hostAllowed holds for a name of plain labels, or a dotted IPv4 address. A
// name whose last label reads as a number, in any base, is an address to some
// parsers, so only the one full spelling passes.
bool hostAllowed(std::string_view host) {
    if (host.empty() || host.size() > 253) return false;
    std::size_t labels = 0;
    bool octets = true;
    std::string_view last;
    for (std::string_view rest = host;;) {
        const std::size_t dot = rest.find('.');
        last = rest.substr(0, dot);
        if (last.empty() || last.size() > 63 || last.front() == '-' || last.back() == '-') return false;
        if (!std::all_of(last.begin(), last.end(), [](char c) { return alnum(c) || c == '-'; })) return false;
        const int n = smallNumber(last);
        octets = octets && n >= 0 && n <= 255;
        ++labels;
        if (dot == std::string_view::npos) break;
        rest.remove_prefix(dot + 1);
    }
    if (digits(last) || last.starts_with("0x")) return octets && labels == 4;
    return true;
}

constexpr const char *kBadAddress = "Enter an address like https://ch.army.";

struct Parts {
    std::string origin;
    std::string host;
    bool loopback = false;
    std::string error;
};

// readOrigin reads a scheme, host, and port with nothing around them.
Parts readOrigin(std::string_view s) {
    Parts out;
    const auto fail = [&](const char *why) {
        out.error = why;
        return out;
    };
    const std::size_t colon = s.find("://");
    if (colon == std::string_view::npos) return fail(kBadAddress);
    const std::string scheme = lower(s.substr(0, colon));
    s.remove_prefix(colon + 3);
    if (scheme != "https" && scheme != "http") return fail("The address must start with https://.");
    if (std::any_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x80; }))
        return fail("Enter an international name in its xn-- form.");
    if (s.find('@') != std::string_view::npos) return fail("The address cannot hold a user name.");
    if (s.find_first_of("/?#\\") != std::string_view::npos) return fail("Enter only the server, with nothing after it.");

    std::string_view host, port;
    bool hasPort = false;
    if (s.starts_with("[")) {
        const std::size_t end = s.find(']');
        if (end == std::string_view::npos) return fail(kBadAddress);
        host = s.substr(0, end + 1);
        if (host != "[::1]") return fail("The only IPv6 address taken is [::1].");
        s.remove_prefix(end + 1);
        hasPort = !s.empty();
        if (hasPort && s[0] != ':') return fail(kBadAddress);
        if (hasPort) port = s.substr(1);
        out.host = host;
    } else {
        const std::size_t at = s.find(':');
        host = s.substr(0, at);
        hasPort = at != std::string_view::npos;
        if (hasPort) port = s.substr(at + 1);
        out.host = lower(host);
        if (!hostAllowed(out.host)) return fail(kBadAddress);
    }
    out.loopback = out.host == "localhost" || out.host == "127.0.0.1" || out.host == "[::1]";
    if (scheme == "http" && !out.loopback) return fail("The address must start with https://.");
    if (hasPort) {
        const int n = smallNumber(port);
        if (n < 1 || n > 65535) return fail("The port is not valid.");
        if (n != (scheme == "https" ? 443 : 80)) out.host += ":" + std::to_string(n);
    }
    out.origin = scheme + "://" + out.host;
    return out;
}

} // namespace

std::string Server::agentUrl() const {
    const std::string_view rest = std::string_view(origin_).substr(origin_.find(':'));
    return (origin_.starts_with("https:") ? "wss" : "ws") + std::string(rest) + "/obs/agent";
}

std::string Server::url(std::string_view path) const { return origin_ + std::string(path); }

ServerResult parseServer(std::string_view text) {
    while (text.starts_with(' ')) text.remove_prefix(1);
    while (text.ends_with(' ')) text.remove_suffix(1);
    ServerResult out;
    if (text.empty() || text.size() > kMostText) {
        out.error = kBadAddress;
        return out;
    }
    Parts parts = readOrigin(text);
    if (!parts.error.empty()) {
        out.error = std::move(parts.error);
        return out;
    }
    Server s;
    s.origin_ = std::move(parts.origin);
    s.host_ = std::move(parts.host);
    s.loopback_ = parts.loopback;
    out.server = std::move(s);
    return out;
}

std::optional<std::string> linkPageHost(std::string_view url, bool loopbackServer) {
    if (url.size() > kMostUrl) return std::nullopt;
    const bool plain = std::all_of(url.begin(), url.end(), [](char c) {
        return c > 0x20 && c < 0x7F && std::string_view("\"<>\\^`{|}#").find(c) == std::string_view::npos;
    });
    if (!plain) return std::nullopt;
    const std::size_t scheme = url.find("://");
    if (scheme == std::string_view::npos) return std::nullopt;
    Parts parts = readOrigin(url.substr(0, url.find_first_of("/?", scheme + 3)));
    if (!parts.error.empty()) return std::nullopt;
    if (!loopbackServer && !parts.origin.starts_with("https://")) return std::nullopt;
    return std::move(parts.host);
}

} // namespace charmy
