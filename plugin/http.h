// SPDX-License-Identifier: GPL-2.0-or-later
// Small HTTP requests on the network thread, and what every use of curl has in
// common. Only connection.cpp and link.cpp include this.
#pragma once

#include "core/server.h"

#include <chrono>
#include <cstddef>
#include <curl/curl.h>
#include <functional>
#include <map>
#include <memory>
#include <string>

#if LIBCURL_VERSION_NUM < 0x075600
#error "curl 7.86 or newer is needed, for websockets"
#endif

namespace charmy {

// curlProblem says why the running curl cannot be used, or "". protocols is a
// list ended by null, and features are CURL_VERSION bits: the running curl's
// own when null and negative.
std::string curlProblem(const char *const *protocols = nullptr, int features = -1);

#ifdef CHARMY_TESTING
// testCaFile names the CA file to trust, when not empty. Only the tests' own
// build of the library has it. Set it before a Connection starts.
std::string &testCaFile();
#endif

// setUp sets what every handle shares: normal TLS checks, no redirects, no
// other protocol, no proxy for loopback, and connect timeouts. A false return
// means the handle must not be used.
[[nodiscard]] bool setUp(CURL *easy, const Server &server, bool websocket);

struct CurlList {
    curl_slist *list = nullptr;
    CurlList() = default;
    CurlList(const CurlList &) = delete;
    CurlList &operator=(const CurlList &) = delete;
    ~CurlList() { curl_slist_free_all(list); }
    [[nodiscard]] bool add(const std::string &line);
};

// Http runs requests on a multi handle its owner drives. One thread owns it.
class Http {
public:
    // Done takes the status, 0 for no whole answer, and the body.
    using Done = std::function<void(long status, const std::string &body)>;

    struct Request {
        const char *method = "GET";
        std::string path;
        std::string bearer;
        std::string json; // the body, if any
    };

    Http(CURLM *multi, std::chrono::milliseconds timeout);
    Http(const Http &) = delete;
    Http &operator=(const Http &) = delete;
    ~Http(); // ends every request without calling its done

    // start calls done later, from finished. It returns false when the request
    // could not be made, and then done is never called.
    [[nodiscard]] bool start(const Server &server, const Request &request, Done done);
    // finished takes a handle curl is done with, and returns false for one
    // that is not a request's.
    bool finished(CURL *easy, CURLcode code);

private:
    struct Running;
    CURLM *multi_;
    std::chrono::milliseconds timeout_;
    std::map<CURL *, std::unique_ptr<Running>> running_;
};

} // namespace charmy
