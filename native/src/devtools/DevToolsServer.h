#pragma once

#include "devtools/DevToolsHub.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace xgu::devtools {

// A minimal HTTP + WebSocket server for the Chrome DevTools protocol, bound to
// 127.0.0.1 only. It answers the discovery endpoints (/json, /json/list,
// /json/version) and upgrades /devtools/page/<id> to a WebSocket. Requests
// whose Host header is not the loopback address are refused, so a web page in
// a browser cannot reach it through DNS rebinding, and so are those a page of
// another site makes directly: browsers let any page open a WebSocket to
// 127.0.0.1, but they name the page in the Origin header.
//
// One thread does all the socket work. send() only queues, so a client that
// stopped reading can hold up neither the runtime thread nor stop(). select()
// watches a limited number of sockets, so one that opens a connection and never
// becomes a session has to give its place up: after `requestTimeout`, or at once
// when another client needs it.
class DevToolsServer {
public:
    static constexpr std::chrono::milliseconds kRequestTimeout{10000};

    explicit DevToolsServer(DevToolsHub& hub, std::chrono::milliseconds requestTimeout = kRequestTimeout);
    ~DevToolsServer();

    // `port` 0 picks a free one. False when the socket cannot be bound.
    bool start(uint16_t port);
    void stop();
    bool running() const { return running_.load(std::memory_order_acquire); }
    uint16_t port() const { return port_; }

    // Any thread. Quietly does nothing for a connection that is gone.
    void send(ConnectionId connection, std::string_view text);
    void close(ConnectionId connection);

private:
    struct Client;

    void loop();
    void acceptClient();
    // False when the client has to be dropped.
    bool onReadable(Client& client);
    bool handleHttp(Client& client);
    bool handleFrames(Client& client);
    // Any thread: adds to what the server thread will send. After the `last`
    // bytes the connection is closed.
    void queue(Client& client, std::string_view bytes, bool last = false);
    // Sends what the socket takes now; false when the client has to be dropped.
    bool flush(Client& client);
    void drop(const std::shared_ptr<Client>& client);
    void wake();
    std::shared_ptr<Client> find(ConnectionId connection);

    DevToolsHub& hub_;
    const std::chrono::milliseconds requestTimeout_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stopRequested_{false};
    uint16_t port_ = 0;
    uintptr_t listenSocket_;
    uintptr_t wakeSocket_; // a UDP socket connected to itself: select() waits on sockets only
    std::thread thread_;
    std::mutex clientsMutex_;
    std::map<ConnectionId, std::shared_ptr<Client>> clients_;
    ConnectionId nextConnection_ = 1;
    bool winsockStarted_ = false;
};

} // namespace xgu::devtools
