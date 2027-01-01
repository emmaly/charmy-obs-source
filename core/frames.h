// SPDX-License-Identifier: GPL-2.0-or-later
// What is read from the server, and what waits to go to it. Nothing here
// locks.
#pragma once

#include "core/wire.h"

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <string_view>

namespace charmy {

// Reassembler makes whole text messages from the chunks of frames.
class Reassembler {
public:
    // Untyped is a data frame that says neither text nor binary. An old curl
    // gives continuations so, without saying which is the last.
    enum class Kind { Text, Binary, Untyped };
    enum class Result { More, Message, Binary, TooBig, Unreadable };

    explicit Reassembler(std::size_t most = wire::kMaxFrame) : most_(most) {}

    // add takes the next chunk. left is how much of its frame is still to
    // come, and more says that another frame follows in the same message.
    [[nodiscard]] Result add(Kind kind, bool more, std::string_view chunk, std::size_t left);
    std::string take(); // the message, after Message
    void clear();

private:
    std::size_t most_;
    std::size_t frames_ = 0;
    std::string text_;
};

// Outbox is what waits to be sent on one connection.
class Outbox {
public:
    enum class Kind { Hello, Pong, Paused, Report, Event, Result };
    static constexpr std::size_t kMost = 256;                           // waiting events and results
    static constexpr std::size_t kMostBytes = std::size_t{1024} * 1024; // of them

    // push returns false when the frame is refused: too big, or too much is
    // waiting. A hello, pong, paused, or report takes the place of one that
    // waits. A pong goes first and the rest go last. Paused drops the report
    // and the events that wait.
    [[nodiscard]] bool push(Kind kind, std::string frame);
    std::optional<std::string> pop();
    void clear();
    std::size_t size() const { return waiting_.size(); }

private:
    struct Entry {
        Kind kind;
        std::string frame;
    };
    static bool counted(Kind kind) { return kind == Kind::Event || kind == Kind::Result; }
    void drop(Kind kind);

    std::deque<Entry> waiting_;
    std::size_t count_ = 0; // of events and results
    std::size_t bytes_ = 0;
};

} // namespace charmy
