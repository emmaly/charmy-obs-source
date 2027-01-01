// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/backoff.h"

#include <algorithm>

namespace charmy {

Backoff::Backoff(Wait least, Wait most) : least_(least), most_(std::max(least, most)), span_(least) {}

Backoff::Wait Backoff::next(double random) {
    span_ = std::min(most_, span_ * 2);
    const double part = 0.5 + std::clamp(random, 0.0, 1.0) / 2;
    const Wait wait(static_cast<Wait::rep>(static_cast<double>(span_.count()) * part));
    return std::clamp(wait, least_, most_);
}

Ending endingForClose(int closeCode) {
    switch (closeCode) {
    case 4009: return Ending::AlreadyConnected;
    case 1008: return Ending::Refused; // also for a newer connection, and for a rate
    case 1002: // protocol error, as for a version the server does not speak
    case 1003: // binary
    case 1007: // not UTF-8
    case 1009: // too big
        return Ending::Protocol;
    default: return Ending::Lost;
    }
}

Ending endingForStatus(long httpStatus) {
    if (httpStatus == 401) return Ending::NotAccepted;
    if (httpStatus == 503) return Ending::NotReady;
    if (httpStatus == 0 || httpStatus == 429 || httpStatus >= 500) return Ending::Lost;
    return Ending::WrongServer;
}

bool takenAway(Ending e) { return e == Ending::NotAccepted || e == Ending::Refused; }

std::string statusText(Ending e) {
    switch (e) {
    case Ending::Refused: return "The server ended this connection. Trying again. Connect again if this continues.";
    case Ending::Lost: return "The connection was lost. Trying again.";
    case Ending::AlreadyConnected: return "Another OBS is already connected for this channel. Trying again in a minute.";
    case Ending::NotAccepted: return "The server did not accept this connection. Connect again if this continues.";
    case Ending::NotReady: return "The server is not ready. Trying again.";
    case Ending::WrongServer: return "The server did not answer as expected. Check the server address.";
    case Ending::Protocol: return "The server and this plugin did not understand each other. Check for a plugin update.";
    case Ending::Certificate: return "The server's certificate was not accepted, so nothing was sent.";
    case Ending::NoSuchHost: return "The server could not be found. Trying again.";
    }
    return "The connection was lost. Trying again.";
}

} // namespace charmy
