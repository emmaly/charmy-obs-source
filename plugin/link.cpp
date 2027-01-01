// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/link.h"

#include <utility>

namespace charmy {

void Link::step(LinkFlow::Time now) {
    if (cancelled_) return;
    take(flow_.expire(now));
    if (cancelled_) return;
    switch (flow_.ask(now)) {
    case LinkFlow::Ask::Nothing: break;
    case LinkFlow::Ask::Start: request("/api/obs/link", {}); break;
    case LinkFlow::Ask::Poll:
        polling_ = true;
        request("/api/obs/link/poll", flow_.pollBody());
        break;
    }
}

void Link::request(const char *path, std::string body) {
    Http::Request r;
    r.method = "POST";
    r.path = path;
    r.json = std::move(body);
    const bool sent = http_.start(server_, r, [self = shared_from_this()](long status, const std::string &answer) {
        self->polling_ = false;
        self->take(self->flow_.answered(std::chrono::steady_clock::now(), status, answer));
    });
    if (sent) return;
    polling_ = false;
    take(flow_.answered(std::chrono::steady_clock::now(), 0, {}));
}

void Link::take(LinkFlow::Outcome outcome) {
    using Kind = LinkFlow::Outcome::Kind;
    if (outcome.kind == Kind::Nothing) return;
    if (!outcome.result.token.empty() && (cancelled_ || outcome.kind == Kind::Failed))
        callbacks_.unwanted(std::move(outcome.result.token));
    if (cancelled_) return;
    switch (outcome.kind) {
    case Kind::Nothing: break;
    case Kind::Show: callbacks_.show(outcome); break;
    case Kind::Done: callbacks_.done(std::move(outcome.result)); break;
    case Kind::Failed: callbacks_.failed(outcome.text); break;
    }
}

} // namespace charmy
