// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/eventqueue.h"
#include "tests/check.h"

#include <atomic>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>

using namespace charmy;

static Raised raised(std::int64_t item, std::string source = "s") {
    Raised r;
    r.what = Raised::What::Transform;
    r.source = std::move(source);
    r.item = item;
    r.at = MonotonicTime(std::chrono::seconds(item));
    return r;
}

static Raised muted(std::int64_t item, std::string scope = {}, Raised::What what = Raised::What::Muted) {
    Raised r = raised(item);
    r.what = what;
    r.scope = std::move(scope);
    return r;
}

TEST(transforms_of_one_item_are_one) {
    EventQueue q;
    q.open([] {});
    for (int i = 0; i < 5000; ++i) {
        Raised r = raised(1);
        r.at = MonotonicTime(std::chrono::seconds(i));
        q.push(r);
        r.scope = "c-1";
        q.push(r);
        r.holder = "h";
        q.push(r);
    }
    const auto got = q.take();
    CHECK(!got.full && got.all.size() == 3);
    CHECK(got.all[0].first == MonotonicTime() && got.all[0].at == MonotonicTime(std::chrono::seconds(4999)));
}

TEST(a_full_one_keeps_what_cannot_be_read) {
    EventQueue q;
    q.open([] {});
    q.push(muted(5, "c-1"));
    q.push(muted(6, {}, Raised::What::Output)); // these say what no reading would
    q.push(muted(7, {}, Raised::What::MediaEnded));
    for (int i = 8; i < 3000; ++i) q.push(muted(i));
    q.push(muted(3000, "c-2"));
    auto got = q.take();
    CHECK(got.full && got.all.size() == 4 && got.all[0].item == 5 && got.all[3].item == 3000);
    CHECK(got.since == MonotonicTime(std::chrono::seconds(8)));
    // Too many of those too: the oldest leave.
    for (int i = 1; i < 3000; ++i) q.push(muted(i, "c-3"));
    got = q.take();
    CHECK(got.full && got.all.size() == EventQueue::kMost && got.all.back().item == 2999);
    CHECK(got.since == MonotonicTime(std::chrono::seconds(1)));
    CHECK(!q.take().full);
}

TEST(closed_holds_nothing_of_before) {
    EventQueue q;
    q.open([] {});
    for (int i = 1; i < 3000; ++i) q.push(muted(i));
    q.close();
    q.open([] {});
    const auto got = q.take();
    CHECK(!got.full && got.all.empty() && got.since == MonotonicTime::max());
}

TEST(one_post_for_a_drain) {
    EventQueue q;
    int posts = 0;
    q.push(raised(0)); // not open
    q.open([&] { ++posts; });
    for (int i = 1; i <= 5; ++i) q.push(raised(i));
    CHECK(posts == 1);
    auto got = q.take();
    CHECK(got.all.size() == 5 && got.all[0].item == 1 && got.all[4].item == 5 && !got.full);
    CHECK(q.take().all.empty());
    q.push(raised(6));
    CHECK(posts == 2 && q.take().all.size() == 1);
}

TEST(a_full_one_is_emptied) {
    EventQueue q;
    int posts = 0;
    q.open([&] { ++posts; });
    for (std::size_t i = 0; i < EventQueue::kMost; ++i) q.push(muted(1));
    auto got = q.take();
    CHECK(got.all.size() == 1024 && !got.full);
    for (std::size_t i = 0; i < EventQueue::kMost + 5; ++i) q.push(muted(1));
    got = q.take();
    CHECK(got.full && got.all.empty() && posts == 2);
    q.push(raised(2));
    got = q.take();
    CHECK(!got.full && got.all.size() == 1);
}

TEST(a_post_that_fails_is_tried_again) {
    EventQueue q;
    int tries = 0;
    q.open([&] {
        if (++tries == 1) throw std::runtime_error("post");
    });
    q.push(raised(1));
    q.push(raised(2));
    q.push(raised(3));
    CHECK(tries == 2 && q.take().all.size() == 3);
}

TEST(nothing_after_close) {
    EventQueue q;
    int posts = 0;
    q.open([&] { ++posts; });
    q.push(raised(1));
    q.close();
    q.push(raised(2));
    CHECK(posts == 1 && q.take().all.empty());
}

// 4 threads, taken as they push, and closed while they do.
TEST(threads) {
    EventQueue q;
    std::atomic<bool> closed{false}, late{false}, stop{false};
    std::atomic<int> posts{0}, pushed{0};
    q.open([&] {
        if (closed) late = true;
        ++posts;
    });
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
            for (std::int64_t i = 1; !stop; ++i) {
                q.push(raised(i, std::to_string(t)));
                ++pushed;
            }
        });
    std::map<std::string, std::int64_t> last;
    bool ordered = true;
    for (int seen = 0; seen < 20'000;) {
        const auto got = q.take();
        seen += static_cast<int>(got.all.size()) + (got.full ? 1 : 0);
        if (got.full) last.clear(); // what came next from each may be lost
        for (const Raised &r : got.all) {
            const auto before = last.find(r.source);
            // Else not one was lost.
            ordered = ordered && (before == last.end() || r.item == before->second + 1);
            last[r.source] = r.item;
        }
    }
    q.close();
    closed = true;
    const int before = pushed;
    while (pushed < before + 1000) std::this_thread::yield();
    stop = true;
    for (auto &t : threads) t.join();
    CHECK(ordered && !late && posts > 0 && q.take().all.empty());
}
