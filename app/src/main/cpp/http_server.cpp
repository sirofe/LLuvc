#include "http_server.h"

#include "frame_pipeline.h"
#include "log.h"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sstream>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace http_server {
namespace {

constexpr const char *kBoundary = "frame";
constexpr const char *kStreamPath = "/stream.mjpg";

std::mutex g_mu;
int g_listenFd = -1;
std::atomic<bool> g_running{false};
std::atomic<int> g_port{0};
std::atomic<int> g_clients{0};
std::atomic<uint64_t> g_generation{0};
std::thread g_acceptThread;

// 每个 URL 位置对应一个通道号 + revision，换槽后旧客户端必须退出，避免串台。
struct Route {
    int channel = -1;
    uint64_t revision = 0;
};
Route g_routes[kChannelCount];
std::mutex g_routeMu;

Route lookup(int position) {
    std::lock_guard<std::mutex> lock(g_routeMu);
    if (position < 0 || position >= kChannelCount) return Route();
    return g_routes[position];
}

void write_all(int fd, const void *data, size_t len) {
    const char *p = static_cast<const char *>(data);
    size_t left = len;
    while (left > 0) {
        ssize_t n = ::send(fd, p, left, MSG_NOSIGNAL);
        if (n <= 0) {
            if (errno == EINTR) continue;
            return;
        }
        p += n;
        left -= static_cast<size_t>(n);
    }
}

std::string simple_response(const char *status, const char *contentType, const std::string &body) {
    std::ostringstream ss;
    ss << "HTTP/1.1 " << status << "\r\n"
       << "Content-Type: " << contentType << "\r\n"
       << "Content-Length: " << body.size() << "\r\n"
       << "Cache-Control: no-cache\r\n"
       << "Connection: close\r\n"
       << "\r\n"
       << body;
    return ss.str();
}

std::string build_index_html() {
    std::ostringstream ss;
    ss << "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
       << "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
       << "<title>LLuvc</title></head><body style=\"margin:0;background:#111;color:#eee;"
       << "font-family:sans-serif;text-align:center\">"
       << "<h1 style=\"margin:12px\">LLuvc</h1>"
       << "<p style=\"opacity:.7;margin:0 12px 12px;font-size:14px\">USB 摄像头直推 · 三路</p>";

    std::lock_guard<std::mutex> lock(g_routeMu);
    bool any = false;
    for (int i = 0; i < kChannelCount; ++i) {
        if (g_routes[i].channel < 0) continue;
        any = true;
        const int number = i + 1;
        ss << "<h2>通道 " << number << "</h2>"
           << "<img src='/stream/" << number << ".mjpg' style='max-width:100%;height:auto'"
           << " alt='通道 " << number << "'>";
    }
    if (!any) ss << "<p style=\"opacity:.6\">尚未添加通道</p>";
    ss << "</body></html>";
    return ss.str();
}

std::string build_status_json() {
    std::ostringstream ss;
    ss << "{\"running\":" << (g_running.load() ? "true" : "false")
       << ",\"port\":" << g_port.load()
       << ",\"clients\":" << g_clients.load()
       << ",\"subscribers\":" << total_subscribers()
       << ",\"stream\":\"" << kStreamPath << "\""
       << ",\"channels\":[";

    bool first = true;
    {
        std::lock_guard<std::mutex> lock(g_routeMu);
        for (int i = 0; i < kChannelCount; ++i) {
            if (g_routes[i].channel < 0) continue;
            const int ch = g_routes[i].channel;
            if (!first) ss << ',';
            first = false;
            ss << "{\"index\":" << (i + 1)
               << ",\"url\":\"/stream/" << (i + 1) << ".mjpg\""
               << ",\"active\":true"
               << ",\"subscribers\":" << pipeline::subscriber_count(ch)
               << ",\"frames\":" << pipeline::frame_count(ch)
               << "}";
        }
    }
    ss << "]}";
    return ss.str();
}

/** /stream.mjpg -> 0；/stream/N.mjpg -> N-1；不匹配返回 -1。 */
int resolve_position(const std::string &path) {
    if (path == kStreamPath) return 0;

    const std::string prefix = "/stream/";
    const std::string suffix = ".mjpg";
    if (path.rfind(prefix, 0) != 0) return -1;
    if (path.size() <= prefix.size() + suffix.size()) return -1;
    if (path.compare(path.size() - suffix.size(), suffix.size(), suffix) != 0) return -1;

    std::string mid = path.substr(prefix.size(), path.size() - prefix.size() - suffix.size());
    if (mid.size() != 1) return -1;
    int n = mid[0] - '0';
    if (n < 1 || n > kChannelCount) return -1;
    return n - 1;
}

std::string read_request_line(int fd) {
    std::string line;
    char c = 0;
    int total = 0;
    bool firstLineDone = false;
    std::string first;

    while (total < 16384) {
        ssize_t n = ::recv(fd, &c, 1, 0);
        if (n <= 0) return first;
        ++total;

        if (c == '\r') continue;
        if (c == '\n') {
            if (line.empty()) return first;    // 空行 = 请求头结束
            if (first.empty()) first = line;
            line.clear();
            firstLineDone = true;
            continue;
        }
        if (!firstLineDone) line.push_back(c);
    }
    return first;
}

void stream_mjpeg(int fd, int position, int channel, uint64_t revision, uint64_t generation) {
    pipeline::subscriber_add(channel);
    g_clients.fetch_add(1, std::memory_order_relaxed);

    std::ostringstream head;
    head << "HTTP/1.1 200 OK\r\n"
         << "Content-Type: multipart/x-mixed-replace; boundary=" << kBoundary << "\r\n"
         << "Cache-Control: no-cache, no-store, must-revalidate\r\n"
         << "Pragma: no-cache\r\n"
         << "Connection: close\r\n"
         << "Access-Control-Allow-Origin: *\r\n"
         << "\r\n";
    const std::string header = head.str();
    write_all(fd, header.data(), header.size());

    uint64_t lastSeq = 0;
    std::vector<uint8_t> jpeg;
    jpeg.reserve(256 * 1024);

    while (g_running.load()) {
        {
            std::lock_guard<std::mutex> lock(g_routeMu);
            if (g_generation.load() != generation) break;
            if (position < 0 || position >= kChannelCount) break;
            if (g_routes[position].revision != revision) break;
            if (g_routes[position].channel != channel) break;
        }

        if (!pipeline::copy_http_frame_if_newer(channel, lastSeq, jpeg) || jpeg.empty()) {
            usleep(5000);
            continue;
        }

        char partHeader[128];
        int hl = snprintf(partHeader, sizeof(partHeader),
                          "--%s\r\nContent-Type: image/jpeg\r\nContent-Length: %zu\r\n\r\n",
                          kBoundary, jpeg.size());
        write_all(fd, partHeader, static_cast<size_t>(hl));
        write_all(fd, jpeg.data(), jpeg.size());
        write_all(fd, "\r\n", 2);
    }

    pipeline::subscriber_remove(channel);
    g_clients.fetch_sub(1, std::memory_order_relaxed);
}

void handle_client(int fd) {
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    std::string requestLine = read_request_line(fd);
    if (requestLine.empty()) {
        ::close(fd);
        return;
    }

    // "GET /path HTTP/1.1"
    std::istringstream iss(requestLine);
    std::string method, path, version;
    iss >> method >> path >> version;

    size_t q = path.find('?');
    if (q != std::string::npos) path = path.substr(0, q);

    if (method != "GET" && method != "HEAD") {
        std::string resp = simple_response("405 Method Not Allowed", "text/plain", "method not allowed");
        write_all(fd, resp.data(), resp.size());
        ::close(fd);
        return;
    }

    if (path == "/") {
        std::string body = build_index_html();
        std::string resp = simple_response("200 OK", "text/html; charset=utf-8", body);
        write_all(fd, resp.data(), resp.size());
        ::close(fd);
        return;
    }

    if (path == "/status") {
        std::string body = build_status_json();
        std::string resp = simple_response("200 OK", "application/json; charset=utf-8", body);
        write_all(fd, resp.data(), resp.size());
        ::close(fd);
        return;
    }

    if (path == "/favicon.ico") {
        std::string resp = simple_response("404 Not Found", "text/plain", "not found");
        write_all(fd, resp.data(), resp.size());
        ::close(fd);
        return;
    }

    int position = resolve_position(path);
    if (position < 0) {
        std::string resp = simple_response("404 Not Found", "text/plain", "not found");
        write_all(fd, resp.data(), resp.size());
        ::close(fd);
        return;
    }

    Route route = lookup(position);
    uint64_t generation = g_generation.load();
    if (route.channel < 0) {
        std::string resp = simple_response("404 Not Found", "text/plain", "channel not active");
        write_all(fd, resp.data(), resp.size());
        ::close(fd);
        return;
    }

    if (method == "HEAD") {
        std::string resp = simple_response("200 OK", "multipart/x-mixed-replace; boundary=frame", "");
        write_all(fd, resp.data(), resp.size());
        ::close(fd);
        return;
    }

    stream_mjpeg(fd, position, route.channel, route.revision, generation);
    ::close(fd);
}

void accept_loop() {
    while (g_running.load()) {
        int listenFd = g_listenFd;
        if (listenFd < 0) break;

        struct sockaddr_in addr {};
        socklen_t addrLen = sizeof(addr);
        int fd = ::accept(listenFd, reinterpret_cast<struct sockaddr *>(&addr), &addrLen);
        if (fd < 0) {
            if (!g_running.load()) break;
            if (errno == EINTR || errno == EAGAIN) continue;
            break;
        }

        // 每个客户端一个 detached 线程；三路并发订阅互不阻塞。
        std::thread(handle_client, fd).detach();
    }
}

}   // namespace

int start(int port) {
    if (port <= 0 || port > 65535) {
        LOGE("http: 端口非法 %d", port);
        return -1;
    }

    std::lock_guard<std::mutex> lock(g_mu);
    if (g_running.load() && g_port.load() == port) return 0;

    if (g_running.load()) {
        stop();
    }

    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        LOGE("http: socket 失败 %s", strerror(errno));
        return -2;
    }

    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (::bind(fd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) < 0) {
        LOGE("http: bind %d 失败 %s", port, strerror(errno));
        ::close(fd);
        return -3;
    }

    if (::listen(fd, 16) < 0) {
        LOGE("http: listen 失败 %s", strerror(errno));
        ::close(fd);
        return -4;
    }

    g_listenFd = fd;
    g_port.store(port);
    g_running.store(true);
    g_generation.fetch_add(1);

    g_acceptThread = std::thread(accept_loop);

    LOGI("http: 监听 0.0.0.0:%d", port);
    return 0;
}

void set_channel_order(const int *slots, int count) {
    std::lock_guard<std::mutex> lock(g_routeMu);
    for (int i = 0; i < kChannelCount; ++i) {
        int channel = (i < count) ? slots[i] : -1;
        if (g_routes[i].channel != channel) {
            g_routes[i].channel = channel;
            ++g_routes[i].revision;
        }
    }
}

void stop() {
    std::lock_guard<std::mutex> lock(g_mu);

    g_running.store(false);
    g_generation.fetch_add(1);

    if (g_listenFd >= 0) {
        ::shutdown(g_listenFd, SHUT_RDWR);
        ::close(g_listenFd);
        g_listenFd = -1;
    }

    if (g_acceptThread.joinable()) {
        g_acceptThread.join();
    }

    g_port.store(0);
    g_clients.store(0);
    LOGI("http: 已停止");
}

bool is_running() { return g_running.load(); }

int port() { return g_port.load(); }

int client_count() { return g_clients.load(); }

int total_subscribers() {
    int total = 0;
    std::lock_guard<std::mutex> lock(g_routeMu);
    for (int i = 0; i < kChannelCount; ++i) {
        if (g_routes[i].channel >= 0) total += pipeline::subscriber_count(g_routes[i].channel);
    }
    return total;
}

}   // namespace http_server
