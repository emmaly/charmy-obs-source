// SPDX-License-Identifier: GPL-2.0-or-later
// Which server addresses the plugin will talk to.
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace charmy {

inline constexpr std::string_view kDefaultServer = "https://ch.army";

struct ServerResult;

// Server is an address parseServer accepted. The origin has one spelling, the
// one Permissions::bindChannel takes.
class Server {
public:
    const std::string &origin() const { return origin_; } // "https://ch.army"
    const std::string &host() const { return host_; }     // as shown, with any port
    bool loopback() const { return loopback_; }
    std::string agentUrl() const;                 // the websocket
    std::string url(std::string_view path) const; // the path starts with "/"

private:
    friend ServerResult parseServer(std::string_view text);
    Server() = default;
    std::string origin_;
    std::string host_;
    bool loopback_ = false;
};

struct ServerResult {
    std::optional<Server> server;
    std::string error; // for the streamer, "" when there is a server
};

// parseServer takes https with a host, or http for localhost, 127.0.0.1, and
// [::1] alone, with an optional port and nothing after it. A name must be
// ASCII, so an international one is given as xn--. The only IPv6 address
// taken is [::1]. Spaces around it are let go, and capitals and a default
// port are normalised.
ServerResult parseServer(std::string_view text);

// linkPageHost is the host to show for the page a link start named, or nothing
// when the address is not one to open: https, with no user name, no fragment,
// and nothing but printable ASCII. Only a server that is itself loopback may
// name a loopback http page.
std::optional<std::string> linkPageHost(std::string_view url, bool loopbackServer = false);

} // namespace charmy
