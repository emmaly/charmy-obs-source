// SPDX-License-Identifier: GPL-2.0-or-later
// When to dial again, and what the streamer is told meanwhile.
#pragma once

#include <chrono>
#include <string>

namespace charmy {

// Backoff spaces out dials. Each wait is drawn from the upper half of a span
// that doubles up to most, and is never under least.
class Backoff {
public:
    using Wait = std::chrono::milliseconds;
    explicit Backoff(Wait least = std::chrono::seconds(1), Wait most = std::chrono::seconds(60));
    // next takes a random number from 0 to 1.
    Wait next(double random);
    void reset() { span_ = least_; }

private:
    Wait least_;
    Wait most_;
    Wait span_;
};

// Ending is why a connection, or a try at one, ended.
enum class Ending {
    Lost,             // no answer, an error, or a close worth trying again after
    AlreadyConnected, // another OBS is connected for the channel
    NotAccepted,      // 401
    NotReady,         // 503
    WrongServer,      // it answered, but not as Charmy's server does
    Protocol,         // one side sent what the other does not allow
    Certificate,      // the TLS certificate was not accepted
    NoSuchHost,
    Refused, // 1008, as for a token that no longer holds
};

Ending endingForClose(int closeCode);    // a websocket close code, 0 for none
Ending endingForStatus(long httpStatus); // the answer to the dial, 0 for none

// takenAway tells whether the server may have taken the connection away, rather
// than lost it: what its commands started is then to stop.
bool takenAway(Ending e);

// statusText is the sentence for the streamer. Only fixed text is in it.
std::string statusText(Ending e);

} // namespace charmy
