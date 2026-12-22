#include "devtools/DevToolsServer.h"

#include "core/Log.h"
#include "devtools/WebSocket.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <utility>
#include <vector>

namespace xgu::devtools {
namespace {

constexpr size_t kMaxHttpHeaderBytes = 16 * 1024;
// What one select() can watch beside the listener and the wake-up socket.
constexpr size_t kMaxClients = FD_SETSIZE - 2;
// A client this far behind is not reading any more. Generous, because one heap
// snapshot or the source of a large bundle is many megabytes.
constexpr size_t kMaxQueuedBytes = 256u * 1024u * 1024u;

std::string lowered(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    return text;
}

// Only the loopback names may appear in Host; anything else is a page in a
// browser that resolved its own domain to 127.0.0.1.
bool isLoopbackHost(std::string_view host, uint16_t port) {
    const std::string value = lowered(trim(host));
    const std::string suffix = ":" + std::to_string(port);
    for (const char* name : {"127.0.0.1", "localhost", "[::1]"}) {
        if (value == name || value == std::string(name) + suffix) {
            return true;
        }
    }
    return false;
}

// A request without an Origin comes from a program, not from a web page. Pages
// that may connect are the DevTools frontend and what this machine serves.
bool isAllowedOrigin(std::string_view origin) {
    const std::string value = lowered(trim(origin));
    if (value.empty() || value.starts_with("devtools://") || value.starts_with("chrome-devtools://")) {
        return true;
    }
    for (const std::string_view scheme : {"http://", "https://"}) {
        if (!value.starts_with(scheme)) {
            continue;
        }
        const std::string_view host = std::string_view(value).substr(scheme.size());
        for (const std::string_view name : {"127.0.0.1", "localhost", "[::1]"}) {
            if (host.starts_with(name) && (host.size() == name.size() || host[name.size()] == ':')) {
                return true;
            }
        }
    }
    return false;
}

uintptr_t makeWakeSocket() {
    const SOCKET wake = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (wake == INVALID_SOCKET) {
        return INVALID_SOCKET;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int length = sizeof(address);
    u_long nonBlocking = 1;
    if (::bind(wake, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
        getsockname(wake, reinterpret_cast<sockaddr*>(&address), &length) == SOCKET_ERROR ||
        ::connect(wake, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
        ioctlsocket(wake, FIONBIO, &nonBlocking) == SOCKET_ERROR) {
        closesocket(wake);
        return INVALID_SOCKET;
    }
    return wake;
}

const char* statusText(int status) {
    switch (status) {
    case 200:
        return "OK";
    case 400:
        return "Bad Request";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    default:
        return "Error";
    }
}

} // namespace

struct DevToolsServer::Client {
    // --- server thread ---
    ConnectionId id = 0;
    SOCKET socket = INVALID_SOCKET;
    std::chrono::steady_clock::time_point connected = std::chrono::steady_clock::now();
    std::string http;
    FrameDecoder frames;
    std::atomic<bool> webSocket{false};

    // --- any thread, under sendMutex ---
    std::mutex sendMutex;
    std::string outbound;
    size_t sent = 0;         // how much of `outbound` is on its way already
    bool closing = false;    // nothing more is queued; the client goes once this is sent
    bool overflowed = false; // too far behind: the client goes now
};

DevToolsServer::DevToolsServer(DevToolsHub& hub, std::chrono::milliseconds requestTimeout)
    : hub_(hub), requestTimeout_(requestTimeout), listenSocket_(INVALID_SOCKET), wakeSocket_(INVALID_SOCKET) {}

DevToolsServer::~DevToolsServer() { stop(); }

bool DevToolsServer::start(uint16_t port) {
    if (running()) {
        return true;
    }
    if (!winsockStarted_) {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
            XGU_LOG_ERROR("DevTools: WSAStartup failed");
            return false;
        }
        winsockStarted_ = true;
    }
    SOCKET listener = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) {
        XGU_LOG_ERROR("DevTools: cannot create a socket (%d)", WSAGetLastError());
        return false;
    }
    // Refuse to share the port with another listener (a browser started with
    // --remote-debugging-port, say) instead of silently splitting connections.
    BOOL exclusive = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (::bind(listener, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR ||
        ::listen(listener, SOMAXCONN) == SOCKET_ERROR) {
        XGU_LOG_ERROR("DevTools: cannot listen on 127.0.0.1:%u (%d); is the port taken?", static_cast<unsigned>(port),
                      WSAGetLastError());
        closesocket(listener);
        return false;
    }
    sockaddr_in bound{};
    int length = sizeof(bound);
    getsockname(listener, reinterpret_cast<sockaddr*>(&bound), &length);
    port_ = ntohs(bound.sin_port);
    listenSocket_ = static_cast<uintptr_t>(listener);
    wakeSocket_ = makeWakeSocket(); // without one, select()'s timeout has to do
    stopRequested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    thread_ = std::thread([this] { loop(); });
    return true;
}

void DevToolsServer::stop() {
    if (!running()) {
        return;
    }
    stopRequested_.store(true, std::memory_order_release);
    wake();
    if (thread_.joinable()) {
        thread_.join();
    }
    running_.store(false, std::memory_order_release);
    port_ = 0;
    if (winsockStarted_) {
        WSACleanup();
        winsockStarted_ = false;
    }
}

std::shared_ptr<DevToolsServer::Client> DevToolsServer::find(ConnectionId connection) {
    std::lock_guard lock(clientsMutex_);
    const auto it = clients_.find(connection);
    return it == clients_.end() ? nullptr : it->second;
}

void DevToolsServer::wake() {
    // Closed only after the server thread has ended and nobody sends any more.
    std::lock_guard lock(clientsMutex_);
    if (wakeSocket_ != INVALID_SOCKET) {
        ::send(static_cast<SOCKET>(wakeSocket_), "", 1, 0);
    }
}

void DevToolsServer::queue(Client& client, std::string_view bytes, bool last) {
    {
        std::lock_guard lock(client.sendMutex);
        if (client.closing || client.overflowed) {
            return;
        }
        if (client.outbound.size() - client.sent + bytes.size() > kMaxQueuedBytes) {
            client.overflowed = true;
            client.outbound.clear();
            client.sent = 0;
        } else {
            client.outbound.append(bytes);
            client.closing = last;
        }
    }
    wake();
}

bool DevToolsServer::flush(Client& client) {
    std::lock_guard lock(client.sendMutex);
    if (client.overflowed) {
        XGU_LOG_WARNING("DevTools: a client stopped reading and was disconnected");
        return false;
    }
    while (client.sent < client.outbound.size()) {
        const int chunk = static_cast<int>(std::min<size_t>(client.outbound.size() - client.sent, 1u << 20));
        const int sent = ::send(client.socket, client.outbound.data() + client.sent, chunk, 0);
        if (sent == SOCKET_ERROR) {
            return WSAGetLastError() == WSAEWOULDBLOCK; // the rest goes when the client has read some
        }
        client.sent += static_cast<size_t>(sent);
    }
    client.outbound.clear();
    client.sent = 0;
    return !client.closing;
}

void DevToolsServer::send(ConnectionId connection, std::string_view text) {
    if (const std::shared_ptr<Client> client = find(connection); client && client->webSocket) {
        queue(*client, encodeFrame(Opcode::Text, text));
    }
}

void DevToolsServer::close(ConnectionId connection) {
    if (const std::shared_ptr<Client> client = find(connection)) {
        queue(*client, encodeFrame(Opcode::Close, {}), true);
    }
}

void DevToolsServer::drop(const std::shared_ptr<Client>& client) {
    {
        std::lock_guard lock(client->sendMutex);
        client->closing = true;
        client->outbound.clear();
        client->sent = 0;
    }
    // Graceful: what was sent just before (an error response, a close frame)
    // still reaches the other side, where an abortive close could discard it.
    shutdown(client->socket, SD_SEND);
    closesocket(client->socket);
    {
        std::lock_guard lock(clientsMutex_);
        clients_.erase(client->id);
    }
    if (client->webSocket) {
        hub_.closeConnection(client->id);
    }
}

void DevToolsServer::acceptClient() {
    const SOCKET accepted = accept(static_cast<SOCKET>(listenSocket_), nullptr, nullptr);
    if (accepted == INVALID_SOCKET) {
        return;
    }
    std::shared_ptr<Client> oldestWithoutSession;
    bool full = false;
    {
        std::lock_guard lock(clientsMutex_);
        full = clients_.size() >= kMaxClients;
        for (const auto& [id, client] : clients_) {
            if (full && !client->webSocket) {
                oldestWithoutSession = client;
                break;
            }
        }
    }
    if (oldestWithoutSession) {
        drop(oldestWithoutSession);
    } else if (full) {
        XGU_LOG_WARNING("DevTools: %zu sessions are open; another client was refused", kMaxClients);
        closesocket(accepted);
        return;
    }
    BOOL noDelay = TRUE;
    setsockopt(accepted, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
    u_long nonBlocking = 1;
    ioctlsocket(accepted, FIONBIO, &nonBlocking);
    auto client = std::make_shared<Client>();
    client->socket = accepted;
    std::lock_guard lock(clientsMutex_);
    client->id = nextConnection_++;
    clients_[client->id] = client;
}

void DevToolsServer::loop() {
    const auto listener = static_cast<SOCKET>(listenSocket_);
    const auto wakeUp = static_cast<SOCKET>(wakeSocket_);
    std::vector<char> buffer(64 * 1024);
    while (!stopRequested_.load(std::memory_order_acquire)) {
        fd_set readable;
        fd_set writable;
        FD_ZERO(&readable);
        FD_ZERO(&writable);
        FD_SET(listener, &readable);
        if (wakeUp != INVALID_SOCKET) {
            FD_SET(wakeUp, &readable);
        }
        std::vector<std::shared_ptr<Client>> snapshot;
        {
            std::lock_guard lock(clientsMutex_);
            for (const auto& [id, client] : clients_) {
                snapshot.push_back(client);
                FD_SET(client->socket, &readable);
                std::lock_guard sendLock(client->sendMutex);
                if (client->closing || client->overflowed || client->sent < client->outbound.size()) {
                    FD_SET(client->socket, &writable);
                }
            }
        }
        // The timeout matters for the clients that say nothing, and when there is
        // no wake-up socket.
        timeval timeout{0, 100 * 1000};
        const int ready = select(0, &readable, &writable, nullptr, &timeout);
        if (ready == SOCKET_ERROR) {
            continue;
        }
        if (wakeUp != INVALID_SOCKET && FD_ISSET(wakeUp, &readable)) {
            while (recv(wakeUp, buffer.data(), static_cast<int>(buffer.size()), 0) > 0) {
            }
        }
        const auto now = std::chrono::steady_clock::now();
        for (const std::shared_ptr<Client>& client : snapshot) {
            bool keep = true;
            if (FD_ISSET(client->socket, &readable)) {
                const int received = recv(client->socket, buffer.data(), static_cast<int>(buffer.size()), 0);
                if (received > 0) {
                    if (client->webSocket) {
                        client->frames.append(buffer.data(), static_cast<size_t>(received));
                    } else {
                        client->http.append(buffer.data(), static_cast<size_t>(received));
                    }
                    keep = onReadable(*client);
                } else {
                    keep = received == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK;
                }
            }
            if (!client->webSocket && now - client->connected > requestTimeout_) {
                keep = false; // it asked nothing, or does not take the answer
            }
            // Also what this very message was answered with, without another round.
            if (!keep || !flush(*client)) {
                drop(client);
            }
        }
        // After the others, because it may close one of them.
        if (FD_ISSET(listener, &readable)) {
            acceptClient();
        }
    }

    // Shutting down: every client goes, and the hub hears about each session.
    std::vector<std::shared_ptr<Client>> remaining;
    {
        std::lock_guard lock(clientsMutex_);
        for (const auto& [id, client] : clients_) {
            remaining.push_back(client);
        }
    }
    for (const std::shared_ptr<Client>& client : remaining) {
        drop(client);
    }
    closesocket(listener);
    listenSocket_ = INVALID_SOCKET;
    std::lock_guard lock(clientsMutex_);
    if (wakeUp != INVALID_SOCKET) {
        closesocket(wakeUp);
        wakeSocket_ = INVALID_SOCKET;
    }
}

bool DevToolsServer::onReadable(Client& client) {
    {
        std::lock_guard lock(client.sendMutex);
        if (client.closing) {
            client.http.clear();
            return true; // it has its last answer; only wait for that to go out
        }
    }
    if (!client.webSocket) {
        return handleHttp(client);
    }
    return handleFrames(client);
}

bool DevToolsServer::handleHttp(Client& client) {
    const size_t end = client.http.find("\r\n\r\n");
    if (end == std::string::npos) {
        return client.http.size() <= kMaxHttpHeaderBytes;
    }
    const std::string head = client.http.substr(0, end);
    std::string rest = client.http.substr(end + 4);
    client.http.clear();

    // Request line: GET <path> HTTP/1.1
    const size_t lineEnd = head.find("\r\n");
    const std::string requestLine = head.substr(0, lineEnd);
    const size_t firstSpace = requestLine.find(' ');
    const size_t secondSpace = requestLine.find(' ', firstSpace + 1);
    if (firstSpace == std::string::npos || secondSpace == std::string::npos) {
        return false;
    }
    const std::string method = requestLine.substr(0, firstSpace);
    std::string path = requestLine.substr(firstSpace + 1, secondSpace - firstSpace - 1);
    if (const size_t query = path.find('?'); query != std::string::npos) {
        path.resize(query);
    }

    std::map<std::string, std::string> headers;
    size_t position = lineEnd == std::string::npos ? head.size() : lineEnd + 2;
    while (position < head.size()) {
        size_t next = head.find("\r\n", position);
        if (next == std::string::npos) {
            next = head.size();
        }
        const std::string_view line(head.data() + position, next - position);
        if (const size_t colon = line.find(':'); colon != std::string_view::npos) {
            headers[lowered(trim(line.substr(0, colon)))] = std::string(trim(line.substr(colon + 1)));
        }
        position = next + 2;
    }

    // Answers and ends the connection.
    const auto respond = [&](int status, const std::string& body) {
        std::string response = "HTTP/1.1 " + std::to_string(status) + " " + statusText(status) +
                               "\r\nContent-Type: application/json; charset=UTF-8\r\nContent-Length: " +
                               std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
        queue(client, response, true);
        return true;
    };

    if (method != "GET") {
        return respond(400, "{}");
    }
    if (!isLoopbackHost(headers["host"], port_)) {
        return respond(403, "{\"error\":\"Host must be 127.0.0.1 or localhost\"}");
    }
    if (!isAllowedOrigin(headers["origin"])) {
        return respond(403, "{\"error\":\"pages of other sites may not connect\"}");
    }

    const bool upgrade = lowered(headers["upgrade"]) == "websocket";
    if (!upgrade) {
        int status = 404;
        const std::string body = hub_.httpResponse(path, status);
        return respond(status, body);
    }

    const std::string key = headers["sec-websocket-key"];
    if (key.empty() || !hub_.hasTarget(path)) {
        return respond(404, "{\"error\":\"no such target\"}");
    }
    queue(client, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  "Sec-WebSocket-Accept: " +
                      webSocketAccept(key) + "\r\n\r\n");
    // Only now may the session talk: its first message has to follow the 101.
    client.webSocket.store(true, std::memory_order_release);
    if (!hub_.openConnection(client.id, path)) {
        return false; // the view went away in between
    }
    if (!rest.empty()) {
        client.frames.append(rest.data(), rest.size());
        return handleFrames(client);
    }
    return true;
}

bool DevToolsServer::handleFrames(Client& client) {
    Opcode opcode = Opcode::Text;
    std::string payload;
    for (;;) {
        switch (client.frames.next(opcode, payload)) {
        case FrameDecoder::Result::NeedMore:
            return true;
        case FrameDecoder::Result::Error:
            return false;
        case FrameDecoder::Result::Message:
            break;
        }
        switch (opcode) {
        case Opcode::Text:
            hub_.receive(client.id, std::move(payload));
            break;
        case Opcode::Ping:
            queue(client, encodeFrame(Opcode::Pong, payload));
            break;
        case Opcode::Close:
            queue(client, encodeFrame(Opcode::Close, {}), true);
            return true;
        default:
            break; // binary and pong frames carry nothing for us
        }
    }
}

} // namespace xgu::devtools
