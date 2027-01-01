// SPDX-License-Identifier: GPL-2.0-or-later
// One link, run on the network thread: LinkFlow with the requests it asks for.
#pragma once

#include "core/linkflow.h"
#include "core/server.h"
#include "plugin/http.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace charmy {

class Link : public std::enable_shared_from_this<Link> {
public:
    struct Callbacks {
        std::function<void(const LinkFlow::Outcome &)> show;
        std::function<void(LinkResult)> done; // not kept anywhere else
        std::function<void(const std::string &text)> failed;
        std::function<void(std::string token)> unwanted; // to be revoked
    };

    Link(Http &http, Server server, Callbacks callbacks)
        : http_(http), server_(std::move(server)), callbacks_(std::move(callbacks)), flow_(server_.loopback()) {}

    void step(LinkFlow::Time now);
    std::optional<LinkFlow::Time> next() const { return flow_.next(); }
    // cancel calls back no more, but for unwanted: a poll in flight may still
    // come back with a token, and that one must be revoked.
    void cancel() { cancelled_ = true; }
    bool polling() const { return polling_; }

private:
    void request(const char *path, std::string body);
    void take(LinkFlow::Outcome outcome);

    Http &http_; // outlives every Link, and drops its requests when it goes
    Server server_;
    Callbacks callbacks_;
    LinkFlow flow_;
    bool cancelled_ = false;
    bool polling_ = false;
};

} // namespace charmy
