#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <netinet/in.h>
#include <optional>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include<sys/time.h>

#include<csignal>
#include<poll.h>
#include "http.hpp"
#include"thread_pool.hpp"

namespace {

constexpr std::size_t kHeaderlim = static_cast<std::size_t>(kMaxRequest);

namespace fs = std::filesystem;

volatile std::sig_atomic_t g_stop = 0;

void on_signal(int)
{
    g_stop = 1;
}

class FDGuard {
public:
    explicit FDGuard(int fd) noexcept : fd_(fd) {}
    FDGuard(const FDGuard&) = delete;
    FDGuard& operator=(const FDGuard&) = delete;

    ~FDGuard()
    {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }

    int get() const noexcept { return fd_; }

private:
    int fd_;
};

void print_errno(const char* what)
{
    std::cerr << what << ": " << std::strerror(errno) << "\n";
}

void print_usage(const char* prog)
{
    std::cout << "用法: " << prog << " [选项]\n"
              << "  -p <端口>   监听端口，默认 " << kDefaultPort << "\n"
              << "  -r <目录>   静态文件根目录，默认 ./www\n"
              << "  -h          显示本帮助\n";
}

std::optional<int> parse_port(const std::string& s)
{
    try {
        std::size_t pos = 0;
        int v = std::stoi(s, &pos);
        if (pos != s.size() || v < 1 || v > 65535) {
            return std::nullopt;
        }
        return v;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

enum class ReadResult {
    Ok,
    TooLarge,
    Closed,
    Error
};

ReadResult read_req(int fd, std::string& raw)
{
    raw.clear();
    char buf[1024];

    for (;;) {
        const std::size_t header_end = raw.find("\r\n\r\n");
        if (header_end != std::string::npos) {
            if (header_end + 4 > kHeaderlim) {
                return ReadResult::TooLarge;
            }
            return ReadResult::Ok;
        }
        if (raw.size() >= kHeaderlim) {
            return ReadResult::TooLarge;
        }

        ssize_t n = 0;
        do {
            n = ::recv(fd, buf, sizeof(buf), 0);
        } while (n < 0 && errno == EINTR);

        if (n < 0) {
            print_errno("recv");
            return ReadResult::Error;
        }
        if (n == 0) {
            return raw.empty() ? ReadResult::Closed : ReadResult::Error;
        }
        raw.append(buf, static_cast<std::size_t>(n));
    }
}

bool send_all(int fd, const std::string& data)
{
    std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t nw = ::send(fd, data.data() + sent,
                                  data.size() - sent, MSG_NOSIGNAL);
        if (nw < 0) {
            if (errno == EINTR) {
                continue;
            }
            print_errno("send");
            return false;
        }
        if (nw == 0) {
            return false;
        }
        sent += static_cast<std::size_t>(nw);
    }
    return true;
}

void send_response(int fd, const HttpResponse& resp, bool have_body)
{
    const std::string bytes = build_resp(resp, have_body);
    (void)send_all(fd, bytes);
}


bool set_timeout(int fd,int second){
    timeval tv{};
    tv.tv_sec=second;
    tv.tv_usec=0;

    if (::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv,
                     static_cast<socklen_t>(sizeof(tv))) < 0) {
        print_errno("setsockopt(SO_RCVTIMEO)");
        return false;
    }

    if (::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv,
                     static_cast<socklen_t>(sizeof(tv))) < 0) {
        print_errno("setsockopt(SO_SNDTIMEO)");
        return false;
    }

    return true;
}

void handle_cli(int fd, const fs::path& root)
{
    std::string raw;
    const ReadResult rr = read_req(fd, raw);
    if (rr == ReadResult::Closed) {
        std::cout << "客户端发送完整请求前关闭连接\n";
        return;
    }
    if (rr == ReadResult::Error) {
        return;
    }
    if (rr == ReadResult::TooLarge) {
        send_response(fd, error_resp(431), true);
        return;
    }

    HttpRequest req;
    const int parse_res = parse_req_line(raw, req);
    if (parse_res != 0) {
        send_response(fd, error_resp(parse_res), true);
        return;
    }
    std::cout << "方法：" << req.method << "目标: " << req.aim
              << " 版本：" << req.version << "\n";

    const int header_res = parse_header(raw, req);
    if (header_res != 0) {
        send_response(fd, error_resp(header_res), req.method != "HEAD");
        return;
    }

    std::cout << "头部解析条数：" << req.headers.size() << std::endl;
    for (const auto& [key, val] : req.headers) {
        std::cout << key << "=[" << val << "]\n";
    }

    const HttpResponse resp = route_resp(req, root);
    send_response(fd, resp, req.method != "HEAD");
}

} // namespace

int main(int argc, char* argv[])
{
    int port = kDefaultPort;
    std::string root = "./www";

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "-p" && i + 1 < argc) {
            auto p = parse_port(argv[++i]);
            if (!p) {
                std::cerr << "错误: 端口号无效: " << argv[i] << "\n";
                return 1;
            }
            port = *p;
        } else if (arg == "-r" && i + 1 < argc) {
            root = argv[++i];
        } else {
            std::cerr << "未知参数: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    std::error_code ec;
    const fs::path root_path = fs::canonical(root, ec);
    if (ec || !fs::is_directory(root_path, ec)) {
        std::cerr << "错误: 静态根目录无效: " << root << ": "
                  << (ec ? ec.message() : "not a directory") << "\n";
        return 1;
    }

    const int raw_fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (raw_fd < 0) {
        print_errno("socket");
        return 1;
    }
    FDGuard listen_fd(raw_fd);

    int yes = 1;
    if (::setsockopt(listen_fd.get(), SOL_SOCKET, SO_REUSEADDR, &yes,
                     static_cast<socklen_t>(sizeof(yes))) < 0) {
        print_errno("setsockopt(SO_REUSEADDR)");
        return 1;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (::bind(listen_fd.get(), reinterpret_cast<sockaddr*>(&addr),
               static_cast<socklen_t>(sizeof(addr))) < 0) {
        print_errno("bind");
        return 1;
    }
    if (::listen(listen_fd.get(), SOMAXCONN) < 0) {
        print_errno("listen");
        return 1;
    }

    std::cout << "mini_http " << kVersion << "\n"
              << "正在监听: http://0.0.0.0:" << port << "\n"
              << "根目录:   " << root_path.string() << "\n";

//线程池启动
    Thread_Pool pool(4);          

    std::signal(SIGINT,on_signal);
    std::signal(SIGTERM,on_signal);

    int exit_status=0;
    while(!g_stop){
        pollfd pfd{};
        pfd.fd=listen_fd.get();
        pfd.events=POLLIN;
        const int ready=::poll(&pfd,1,200);
        if(ready<0){
            if(errno==EINTR){
                continue;
            }
            print_errno("poll");
            exit_status=1;
            break;
        }
        if(ready==0){
            continue;
        }
        if(!(pfd.revents&POLLIN)){
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                std::cerr << "监听 socket 出现错误事件\n";
                exit_status = 1;
                break;
            }
            continue;
        }

    
        sockaddr_in peer{};
        socklen_t peer_len = static_cast<socklen_t>(sizeof(peer));
        const int cli_fd = ::accept(
            listen_fd.get(), reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (cli_fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            print_errno("accept");
            exit_status=1;
            break;
        }
        if(!set_timeout(cli_fd,5)){
            ::close(cli_fd);
            continue;
        }

        
        char ip[INET_ADDRSTRLEN] = {};
        const char* ok = ::inet_ntop(
            AF_INET, &peer.sin_addr, ip, static_cast<socklen_t>(sizeof(ip)));
        std::cout << "客户端: " << (ok ? ip : "?") << ":"
                  << ntohs(peer.sin_port) << "\n";
            
        if (!pool.submit([cli_fd, root_path]() {
                FDGuard client(cli_fd);
                handle_cli(client.get(), root_path);
            })) {
            ::close(cli_fd);
        }
        
    }

    pool.stop();
    return exit_status;
}
