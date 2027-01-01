// SPDX-License-Identifier: GPL-2.0-or-later
#include "plugin/http.h"

#include <string_view>
#include <utility>

namespace charmy {

namespace {

constexpr std::size_t kMostBody = std::size_t{16} << 10;

std::size_t collect(char *data, std::size_t size, std::size_t count, void *into) {
    auto *body = static_cast<std::string *>(into);
    const std::size_t n = size * count;
    if (n > kMostBody - body->size()) return CURL_WRITEFUNC_ERROR;
    body->append(data, n);
    return n;
}

} // namespace

#ifdef CHARMY_TESTING
std::string &testCaFile() {
    static std::string file;
    return file;
}
#endif

std::string curlProblem(const char *const *protocols, int features) {
    const curl_version_info_data *info = curl_version_info(CURLVERSION_NOW);
    if (!protocols) protocols = info ? info->protocols : nullptr;
    if (features < 0) features = info ? info->features : 0;
    if ((features & CURL_VERSION_ASYNCHDNS) == 0)
        return "This computer's libcurl looks up names in a way that could hang OBS, so Charmy cannot connect.";
    for (; protocols && *protocols; ++protocols)
        if (std::string_view(*protocols) == "wss") return {};
    return "This computer's libcurl cannot make secure websocket connections, so Charmy cannot connect.";
}

bool setUp(CURL *easy, const Server &server, bool websocket) {
    const char *protocols = websocket ? (server.loopback() ? "ws,wss" : "wss") : (server.loopback() ? "http,https" : "https");
    bool ok = true;
    const auto set = [&](CURLoption option, auto value) { ok = curl_easy_setopt(easy, option, value) == CURLE_OK && ok; };
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_PROTOCOLS_STR, protocols);
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_SSL_VERIFYPEER, 1L);
    set(CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef _WIN32
    // Windows' own TLS asks whether a certificate was revoked, and without this it
    // fails when nobody can say. OBS does the same.
    set(CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_REVOKE_BEST_EFFORT));
#endif
#ifdef CHARMY_TESTING
    if (!testCaFile().empty()) set(CURLOPT_CAINFO, testCaFile().c_str());
#endif
    set(CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
    set(CURLOPT_HTTP_VERSION, static_cast<long>(CURL_HTTP_VERSION_1_1));
    set(CURLOPT_CONNECTTIMEOUT_MS, 15'000L);
    // With it a websocket would be closed as soon as it was open.
    if (!websocket) set(CURLOPT_FORBID_REUSE, 1L);
    if (server.loopback()) set(CURLOPT_NOPROXY, "*");
    // Without this, taking away a handle that is looking up a name waits for
    // the lookup.
#if LIBCURL_VERSION_NUM >= 0x075700
    (void)curl_easy_setopt(easy, CURLOPT_QUICK_EXIT, 1L);
#endif
    return ok;
}

bool CurlList::add(const std::string &line) {
    curl_slist *next = curl_slist_append(list, line.c_str());
    if (next) list = next;
    return next != nullptr;
}

struct Http::Running {
    CURLM *multi = nullptr;
    CURL *easy = nullptr;
    CurlList headers;
    std::string body;
    Done done;

    Running() = default;
    Running(const Running &) = delete;
    Running &operator=(const Running &) = delete;
    ~Running() {
        if (multi) curl_multi_remove_handle(multi, easy);
        if (easy) curl_easy_cleanup(easy);
    }
};

Http::Http(CURLM *multi, std::chrono::milliseconds timeout) : multi_(multi), timeout_(timeout) {}

Http::~Http() = default;

bool Http::start(const Server &server, const Request &request, Done done) {
    auto r = std::make_unique<Running>();
    r->easy = curl_easy_init();
    if (!r->easy || !setUp(r->easy, server, false)) return false;
    bool ok = r->headers.add("Accept: application/json") && r->headers.add("Expect:");
    if (!request.bearer.empty()) ok = ok && r->headers.add("Authorization: Bearer " + request.bearer);
    const auto set = [&](CURLoption option, auto value) { ok = curl_easy_setopt(r->easy, option, value) == CURLE_OK && ok; };
    const std::string url = server.url(request.path);
    set(CURLOPT_URL, url.c_str());
    set(CURLOPT_TIMEOUT_MS, static_cast<long>(timeout_.count()));
    if (!request.json.empty() || std::string_view(request.method) == "POST") {
        ok = ok && r->headers.add("Content-Type: application/json");
        set(CURLOPT_POSTFIELDSIZE, static_cast<long>(request.json.size()));
        set(CURLOPT_COPYPOSTFIELDS, request.json.c_str());
    }
    set(CURLOPT_CUSTOMREQUEST, request.method);
    set(CURLOPT_HTTPHEADER, r->headers.list);
    set(CURLOPT_WRITEFUNCTION, collect);
    set(CURLOPT_WRITEDATA, &r->body);
    if (!ok || curl_multi_add_handle(multi_, r->easy) != CURLM_OK) return false;
    r->multi = multi_;
    r->done = std::move(done);
    CURL *easy = r->easy;
    running_.emplace(easy, std::move(r));
    return true;
}

bool Http::finished(CURL *easy, CURLcode code) {
    const auto at = running_.find(easy);
    if (at == running_.end()) return false;
    const std::unique_ptr<Running> r = std::move(at->second);
    running_.erase(at);
    long status = 0;
    if (code == CURLE_OK) curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
    r->done(status, r->body);
    return true;
}

} // namespace charmy
