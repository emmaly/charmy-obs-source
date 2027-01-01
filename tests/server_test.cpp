// SPDX-License-Identifier: GPL-2.0-or-later
#include "core/permissions.h"
#include "core/server.h"
#include "tests/check.h"

#include <string>

using namespace charmy;

static std::string origin(std::string_view s) {
    const ServerResult r = parseServer(s);
    if (r.server.has_value() != r.error.empty()) return "both or neither";
    return r.server ? r.server->origin() : "";
}

TEST(takes_https) {
    CHECK(origin("https://ch.army") == "https://ch.army");
    CHECK(origin("  HTTPS://Next.CH.Army:443 ") == "https://next.ch.army");
    CHECK(origin("https://ch.army:8443") == "https://ch.army:8443");
    CHECK(origin("https://ch.army:80") == "https://ch.army:80");
    CHECK(origin("https://xn--bcher-kva.example") == "https://xn--bcher-kva.example");
    CHECK(origin("https://192.168.1.4:8443") == "https://192.168.1.4:8443");
    CHECK(origin("https://localhost") == "https://localhost");
    CHECK(origin(kDefaultServer) == kDefaultServer);
}

TEST(takes_http_for_loopback_only) {
    CHECK(origin("http://localhost:8080") == "http://localhost:8080");
    CHECK(origin("http://LOCALHOST:80") == "http://localhost");
    CHECK(origin("http://127.0.0.1:8080") == "http://127.0.0.1:8080");
    CHECK(origin("http://[::1]:8080") == "http://[::1]:8080");
    for (const char *bad : {"http://ch.army", "http://localhost.evil.com", "http://127.0.0.1.evil.com", "http://127.0.0.2",
                            "http://127.1", "http://2130706433", "http://0x7f.0.0.1", "http://0177.0.0.1", "http://0.0.0.0",
                            "http://[::]", "http://[::ffff:127.0.0.1]", "http://[0:0:0:0:0:0:0:1]", "http://evil.localhost"})
        CHECK(origin(bad).empty());
}

TEST(refuses_everything_else) {
    for (const char *bad :
         {"", " ", "ch.army", "//ch.army", "https://", "https:///", "https://:443", "ftp://ch.army", "wss://ch.army",
          "https:ch.army", "https://user@ch.army", "https://user:pw@ch.army", "https://@ch.army", "http://localhost@evil.com",
          "http://localhost:80@evil.com", "https://ch.army/", "https://ch.army/x", "https://ch.army?x", "https://ch.army#x",
          "https://ch.army\\x", "https://ch.army:", "https://ch.army:0", "https://ch.army:65536", "https://ch.army:0443",
          "https://ch.army:+443", "https://ch.army:4 4", "https://ch.army:99999999999999999999", "https://ch..army",
          "https://.ch.army", "https://ch.army.", "https://-ch.army", "https://ch-.army", "https://ch_x.army",
          "https://ch%2earmy", "https://b\xc3\xbc"
                              "cher.example",
          "https://1.2.3", "https://1.2.3.256", "https://1.2.3.04", "https://1.2.3.4.5", "https://0x1.0x2",
          "https://[2001:db8::1]", "https://[::1", "https://::1", "https://[::1]x", "https://ch.army\nx", "https://ch army"})
        CHECK(origin(bad).empty());
    CHECK(origin(std::string("https://ch.army\0x", 17)).empty());
    CHECK(origin("https://" + std::string(64, 'a') + ".army").empty());
    std::string longName;
    for (int i = 0; i < 64; ++i) longName += "abc.";
    CHECK(origin("https://" + longName + "army").empty());
}

TEST(urls) {
    const Server s = *parseServer("https://Ch.Army:443").server;
    CHECK(s.agentUrl() == "wss://ch.army/obs/agent");
    CHECK(s.url("/api/obs/link") == "https://ch.army/api/obs/link");
    CHECK(s.host() == "ch.army" && !s.loopback());
    const Server l = *parseServer("http://[::1]:81").server;
    CHECK(l.agentUrl() == "ws://[::1]:81/obs/agent");
    CHECK(l.host() == "[::1]:81" && l.loopback());
    CHECK(parseServer("https://localhost").server->loopback());
}

TEST(permissions_take_every_origin) {
    for (const char *s : {"https://ch.army", "https://CH.army:8443", "http://[::1]:8080", "http://localhost:80"}) {
        Permissions p;
        (void)p.bindChannel(origin(s), "123");
        CHECK(p.bound() && p.server() == origin(s));
    }
}

TEST(link_pages) {
    CHECK(linkPageHost("https://ch.army/obs-link?t=abc_-") == "ch.army");
    CHECK(linkPageHost("https://CH.army:443/obs-link") == "ch.army");
    CHECK(linkPageHost("https://ch.army:8443?t=a") == "ch.army:8443");
    CHECK(linkPageHost("https://ch.army") == "ch.army");
    for (const char *local : {"http://127.0.0.1:8080/obs-link?t=a", "http://localhost:8080/x", "HTTP://[::1]:8080/x"}) {
        CHECK(linkPageHost(local, true).has_value());
        CHECK(!linkPageHost(local)); // not from a server elsewhere
    }
    CHECK(linkPageHost("http://127.0.0.1:8080/obs-link?t=a", true) == "127.0.0.1:8080");
    CHECK(linkPageHost("https://ch.army/x", true) == "ch.army");
    CHECK(!linkPageHost("http://ch.army/x", true));
    for (const char *bad : {"", "http://ch.army/obs-link", "javascript:alert(1)", "file:///etc/passwd", "https:///x",
                            "https://a@ch.army/x", "https://ch.army/x#y", "https://ch.army/x y", "https://ch.army/x\ny",
                            "https://ch.army\\@evil.com/", "https://ch.army/\xc3\xbc", " https://ch.army/x",
                            "http://localhost.evil.com/x", "https://ch.army/\"x", "https://ch.army/<x"})
        CHECK(!linkPageHost(bad));
    CHECK(!linkPageHost("https://ch.army/" + std::string(2048, 'a')));
}
