#pragma once
#include <doctest/doctest.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <charconv>
#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <thread>

namespace lyren::test {

#ifdef __APPLE__
    // macOS has neither SOCK_CLOEXEC nor accept4.
    constexpr int sock_cloexec = 0;
    inline int accept4(int fd, sockaddr *addr, socklen_t *len, int) {
        return accept(fd, addr, len);
    }
#else
    constexpr int sock_cloexec = SOCK_CLOEXEC;
#endif

    // Real loopback connections; only the remote service is substituted.
    class Server {
    public:
        explicit Server(std::move_only_function<std::string(std::string_view)> respond)
        : respond_(std::move(respond)) {
            fd_ = socket(AF_INET, SOCK_STREAM | sock_cloexec, 0);
            REQUIRE(fd_ >= 0);
            sockaddr_in address{.sin_family = AF_INET, .sin_addr = {.s_addr = htonl(INADDR_LOOPBACK)}};
            REQUIRE(bind(fd_, reinterpret_cast<sockaddr *>(&address), sizeof address) == 0);
            REQUIRE(listen(fd_, SOMAXCONN) == 0); // macOS refuses what a short backlog cannot hold
            socklen_t size = sizeof address;
            REQUIRE(getsockname(fd_, reinterpret_cast<sockaddr *>(&address), &size) == 0);
            url_ = std::format("http://127.0.0.1:{}", ntohs(address.sin_port));
            thread_ = std::thread([this] {
                for (;;) {
                    int client = accept4(fd_, nullptr, nullptr, sock_cloexec);
                    if (client < 0 || stopping_) {
                        if (client >= 0) {
                            close(client);
                        }
                        return;
                    }
                    std::string request;
                    char buffer[2048];
                    for (;;) {
                        ssize_t n = recv(client, buffer, sizeof buffer, 0);
                        if (n <= 0) {
                            break;
                        }
                        request.append(buffer, static_cast<size_t>(n));
                        // A TLS ClientHello record never carries HTTP headers; break immediately so TLS probes fail fast.
                        if (!request.empty() && static_cast<unsigned char>(request[0]) == 0x16) {
                            break;
                        }
                        const auto header_end = request.find("\r\n\r\n");
                        if (header_end != std::string::npos) {
                            size_t body_size = 0;
                            if (auto at = request.find("Content-Length: "); at != std::string::npos) {
                                at += 16;
                                std::from_chars(request.data() + at, request.data() + request.find("\r\n", at), body_size);
                            }
                            if (request.size() >= header_end + 4 + body_size) {
                                break;
                            }
                        }
                    }
                    std::string response = respond_(request);
                    for (size_t sent = 0; sent < response.size();) {
                        ssize_t n = send(client, response.data() + sent, response.size() - sent, MSG_NOSIGNAL);
                        if (n <= 0) {
                            break;
                        }
                        sent += static_cast<size_t>(n);
                    }
                    close(client);
                }
            });
        }

        ~Server() {
            stopping_ = true;
            shutdown(fd_, SHUT_RDWR);
            // macOS does not wake a blocked accept on shutdown; a connection does.
            sockaddr_in address{};
            socklen_t size = sizeof address;
            if (getsockname(fd_, reinterpret_cast<sockaddr *>(&address), &size) == 0) {
                const int wake = socket(AF_INET, SOCK_STREAM, 0);
                connect(wake, reinterpret_cast<sockaddr *>(&address), size);
                close(wake);
            }
            thread_.join();
            close(fd_);
        }

        const std::string &url() const {
            return url_;
        }

    private:
        int fd_;
        std::atomic<bool> stopping_ = false;
        std::string url_;
        std::move_only_function<std::string(std::string_view)> respond_;
        std::thread thread_;
    };

    inline std::string ok(std::string_view body) {
        return std::format("HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{}", body.size(), body);
    }

} // namespace lyren::test
