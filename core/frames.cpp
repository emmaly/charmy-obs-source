// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/frames.h"

#include <algorithm>
#include <utility>

namespace charmy {

namespace {
constexpr std::size_t kMostFrames = 1024; // in one message
}

Reassembler::Result Reassembler::add(Kind kind, bool more, std::string_view chunk, std::size_t left) {
    if (kind == Kind::Binary) return Result::Binary;
    if (kind == Kind::Untyped) return Result::Unreadable;
    if (chunk.size() > most_ - text_.size() || left > most_ - text_.size() - chunk.size()) return Result::TooBig;
    text_ += chunk;
    if (left > 0) return Result::More;
    if (!more) return Result::Message;
    return ++frames_ >= kMostFrames ? Result::TooBig : Result::More;
}

std::string Reassembler::take() {
    frames_ = 0;
    return std::exchange(text_, {});
}

void Reassembler::clear() { (void)take(); }

bool Outbox::push(Kind kind, std::string frame) {
    if (frame.size() > wire::kMaxFrame) return false;
    if (counted(kind)) {
        if (count_ >= kMost || frame.size() > kMostBytes - bytes_) return false;
        ++count_;
        bytes_ += frame.size();
        waiting_.push_back({kind, std::move(frame)});
        return true;
    }
    drop(kind);
    if (kind == Kind::Paused) {
        drop(Kind::Report);
        drop(Kind::Event);
    }
    if (kind == Kind::Pong) waiting_.push_front({kind, std::move(frame)});
    else waiting_.push_back({kind, std::move(frame)});
    return true;
}

std::optional<std::string> Outbox::pop() {
    if (waiting_.empty()) return std::nullopt;
    Entry e = std::move(waiting_.front());
    waiting_.pop_front();
    if (counted(e.kind)) {
        --count_;
        bytes_ -= e.frame.size();
    }
    return std::move(e.frame);
}

void Outbox::clear() {
    waiting_.clear();
    count_ = bytes_ = 0;
}

void Outbox::drop(Kind kind) {
    std::erase_if(waiting_, [&](const Entry &e) {
        if (e.kind != kind) return false;
        if (counted(kind)) {
            --count_;
            bytes_ -= e.frame.size();
        }
        return true;
    });
}

} // namespace charmy
