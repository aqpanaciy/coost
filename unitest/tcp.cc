#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include "co/co.h"
#include "co/tcp.h"
#include "co/unitest.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <future>

namespace test {

DEF_bool(tcp_wildcard, false, "also bind all interfaces in unitest -tcp -tcp_wildcard");

// tcp_server does not expose the port assigned by bind(..., 0).
static uint16 available_port(const char* ip) {
    co::sockaddr addr(ip, 0);
    sock_t fd = co::tcp_socket(addr.af());
    if (fd == (sock_t)-1) return 0;

    sockaddr_storage sa{};
#ifdef _WIN32
    int len = sizeof(sa);
#else
    socklen_t len = sizeof(sa);
#endif
    uint16 port = 0;
    if (co::bind(fd, addr) == 0 && ::getsockname(fd, (sockaddr*)&sa, &len) == 0) {
        port = sa.ss_family == AF_INET6 ? ntohs(((sockaddr_in6*)&sa)->sin6_port)
                                       : ntohs(((sockaddr_in*)&sa)->sin_port);
    }
    co::close(fd);
    return port;
}

static bool stops_after_disconnect(const char* ip, const char* peer) {
    const uint16 port = available_port(ip);
    if (!port) return false;

    std::atomic<const char*> phase{"start"};
    std::promise<bool> result;
    auto done = result.get_future();
    co::go([=, &phase, result = std::move(result)]() mutable {
        co::tcp_server server(ip, port);
        server.on_connection([](sock_t fd) { co::close(fd); }).start();

        // start() schedules the listener asynchronously. EOF proves that the
        // server accepted and closed the connection before we request stop.
        co::tcp_client client(peer, port);
        for (int i = 0; i < 50; ++i) {
            co::sleep(10);
            if (client.connect(500)) break;
        }
        char byte;
        const bool eof = client.connected() && client.recv(&byte, 1, 1500) == 0;
        client.close();
        phase = "drain";
        while (server.conn_num() != 0) co::sleep(1);

        // No other client may wake accept() while stop() is in progress.
        phase = "stop";
        server.stop();
        phase = "probe";
        result.set_value(eof && server.conn_num() == 0 && !client.connect(500));
    });

    // Keep the deadline independent of the coroutine scheduler. Returning on
    // timeout would leave a live coroutine referencing this stack frame.
    if (done.wait_for(std::chrono::seconds(8)) != std::future_status::ready) {
        std::fprintf(stderr, "TCP timeout: %s port=%u phase=%s\n", ip, unsigned(port), phase.load());
        std::fflush(stderr);
        std::_Exit(124);
    }
    return done.get();
}

DEF_test(tcp) {
    DEF_case(stop_ipv4) {
        EXPECT(stops_after_disconnect("127.0.0.1", "127.0.0.1"));
    }
    DEF_case(stop_ipv6) {
        EXPECT(stops_after_disconnect("::1", "::1"));
    }
    if (FLG_tcp_wildcard) {
        DEF_case(stop_any_ipv4) {
            EXPECT(stops_after_disconnect("0.0.0.0", "127.0.0.1"));
        }
        DEF_case(stop_any_ipv6) {
            EXPECT(stops_after_disconnect("::", "::1"));
        }
    }
}

} // namespace test
