// Exercise libcurl's real HTTP parser without an external server or DNS.
#include "net/sim_inkapp_get.h"

#include <sys/socket.h>
#include <unistd.h>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

using namespace runtime::inkapp;

namespace {
int fixture = -1;
curl_socket_t takeSocket(void*, curlsocktype, curl_sockaddr*) {
    const int fd = fixture;
    fixture = -1;
    return fd;
}
int connected(void*, curl_socket_t, curlsocktype) { return CURL_SOCKOPT_ALREADY_CONNECTED; }
}  // namespace

// Test executable only. Address rejection uses the production socket callback;
// response fixtures instead hand curl one already-connected local socket.
extern "C" CURLMcode __real_curl_multi_add_handle(CURLM*, CURL*);
extern "C" CURLMcode __wrap_curl_multi_add_handle(CURLM* multi, CURL* easy) {
    if (fixture >= 0) {
        assert(!curl_easy_setopt(easy, CURLOPT_OPENSOCKETFUNCTION, takeSocket));
        assert(!curl_easy_setopt(easy, CURLOPT_SOCKOPTFUNCTION, connected));
    }
    return __real_curl_multi_add_handle(multi, easy);
}

int main() {
    net::SimInkappGet get("https://example.org");
    assert(get.available());
    auto run = [&](const char* url, const std::string& response, Code expected, unsigned wanted = 0) {
        int fd[2] = {-1, -1};
        if (!response.empty()) {
            assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, fd));
            assert(write(fd[1], response.data(), response.size()) == static_cast<ssize_t>(response.size()));
            shutdown(fd[1], SHUT_WR);
            fixture = fd[0];
        }
        uint8_t buf[96]{};
        Code code = get.begin({url, uint32_t(std::strlen(url))}, 2000, buf, sizeof(buf));
        assert(code == Code::kOk);
        uint16_t status = 0;
        uint32_t received = 0;
        for (unsigned i = 0; !get.poll(code, status, received); ++i) {
            assert(i < 1000);
            usleep(1000);
        }
        get.stop();
        assert(code == expected && status == wanted);
        if (expected == Code::kOk) assert(received == 4 && !std::memcmp(buf, "NEWS", 4));
        else assert(!received);
        if (fd[1] >= 0) close(fd[1]);
    };
    for (const char* url : {"http://127.0.0.1/", "http://10.0.0.1/", "http://192.0.2.1/", "https://169.254.0.1/"})
        run(url, {}, Code::kDenied);
    const char* url = "http://192.0.2.1/";
    run(url, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nNEWS", Code::kOk, 200);
    run(url, "HTTP/1.1 404 Error\r\nTransfer-Encoding: chunked\r\n\r\n4\r\nNEWS\r\n0\r\n\r\n", Code::kOk, 404);
    run(url, "HTTP/1.1 302 Redirect\r\nLocation: /elsewhere\r\nContent-Length: 4\r\n\r\nNEWS", Code::kOk, 302);
    run(url, "HTTP/1.1 200 OK\r\nContent-Length: 97\r\n\r\n" + std::string(97, 'a'), Code::kQuota);
    run(url, "HTTP/1.1 200 OK\r\nContent-Length: 4\r\nContent-Encoding: gzip\r\n\r\nNEWS", Code::kUnsupported);
    run(url, "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nNEWS", Code::kIo);
    run("https://192.0.2.1/", "not TLS\r\n", Code::kTls);
    std::puts("PASS INKAPP GET address policy, HTTP framing, status, quota, encoding and TLS failure");
}
