#include<iostream>
#include<cstdlib>
#include<optional>
#include<string>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "http.hpp"


namespace {
    class FDGuard {
        public:
            explicit FDGuard(int fd) noexcept : fd_(fd){}
            FDGuard(const FDGuard&) = delete;
            FDGuard& operator=(const FDGuard&) = delete;
             ~FDGuard(){
                if(fd_ >= 0){
                    ::close(fd_);
                }
             }

             int get() const noexcept { return fd_; }


        private:
                int fd_;


    };



void print_errno(const char *what){
    std::cerr<< what <<": "<< std::strerror(errno) <<"\n";
}
void print_usage(const char *prog)
{
    std::cout << "用法: " << prog << " [选项]\n"
              << "  -p <端口>   监听端口，默认 " << kDefaultPort << "\n"
              << "  -r <目录>   静态文件根目录，默认 ./www\n"
              << "  -h          显示本帮助\n";
}

std::optional<int> parse_port(const std::string &s)
{
    try {
        std::size_t pos = 0;
        int v = std::stoi(s, &pos);
        if (pos != s.size() || v < 1 || v > 65535) {
            return std::nullopt;
        }
        return v;
    } catch (const std::exception &) {
        return std::nullopt;
    }
}

void handle_cli(int fd){
    char req_buf[kMaxRequest];
    ssize_t n=0;
    do{
        n=::recv(fd,req_buf,sizeof(req_buf),0);
    }while(n<0 && errno==EINTR);

    if(n<0){
        print_errno("recv");
        return;
    }
    if(n==0){
        std::cout<<"客户端断开连接\n";
        return;
    }

    std::cout<<"收到请求字节数: "<<n<<"\n";

    const std::string body =
        "<!doctype html><meta charset=\"utf-8\">"
        "<h1>mini_http day 1</h1>\n";

    const std::string response =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Length: " + std::to_string(body.size()) + "\r\n"
        "Connection: close\r\n"
        "\r\n" + body;

        std::size_t sent = 0;
        while(sent < response.size()){
            const ssize_t nw=::send(fd,response.data()+sent,
            response.size()-sent,MSG_NOSIGNAL);
            if(nw<0){
                if(errno==EINTR){
                    continue;
                }
                print_errno("send");
                return;
            }
            if(nw==0){
                return;
            }
            sent+=static_cast<std::size_t>(nw);
        }
}


}


int main(int argc,char* argv[]){

    int port=kDefaultPort;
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

    //开始监听

    const int raw_fd=::socket(AF_INET,SOCK_STREAM,0);
    if(raw_fd<0){
        print_errno("socket");
        return 1;
    }
    FDGuard  lis_fd(raw_fd);

    int yes=1;
    if(::setsockopt(lis_fd.get(),SOL_SOCKET,SO_REUSEADDR,&yes,
 static_cast<socklen_t>(sizeof(yes)))<0){
        print_errno("setsockopt(SO_REUSEADDR)");
        return 1;
    }

    sockaddr_in addr{};
    addr.sin_family=AF_INET;
    addr.sin_addr.s_addr=htonl(INADDR_ANY);
    addr.sin_port=htons(static_cast<uint16_t>(port));

    auto is_bind=::bind(lis_fd.get(),reinterpret_cast<sockaddr*>(&addr),
                         static_cast<socklen_t>(sizeof(addr)));
    
    if (is_bind < 0) {
        print_errno("bind");
        return 1;
    }
     auto is_listen=::listen(lis_fd.get(),SOMAXCONN);
     if(is_listen<0){
        print_errno("listen");
        return 1;
     }

     std::cout << "mini_http " << kVersion << "\n"
              << "正在监听: http://0.0.0.0:" << port << "\n"
              << "根目录:   " << root << "暂时无文件\n";

    
    
    for(;;){

        sockaddr_in peer{};
        socklen_t peer_len=static_cast<socklen_t>(sizeof(peer));
        const int cli_fd=::accept(lis_fd.get(),reinterpret_cast<sockaddr*>(&peer),&peer_len);
        if(cli_fd<0){
            if(errno==EINTR){
                continue;  }
                print_errno("accept");
                return 1;
            }

            FDGuard client(cli_fd);
            char buf[INET_ADDRSTRLEN]={};
            const char* ok=::inet_ntop(
           AF_INET,&peer.sin_addr,buf,static_cast<socklen_t>(sizeof(buf))
            );

            std::cout<<"客户端: "<<(ok?buf:"?")<<":"<<ntohs(peer.sin_port)<<"\n";

            handle_cli(client.get());


    }


    return 0;

}
