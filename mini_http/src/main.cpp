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
#include<map>
#include<sstream>
#include <filesystem>
#include <fstream>
#include "http.hpp"


namespace {

    constexpr std::size_t kHeaderlim=static_cast<std::size_t>(kMaxRequest); 

    namespace fs = std::filesystem;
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
//http请求内容
struct HttpRequest{
    std:: string method;
    std:: string aim;
    std:: string version;
    std::map<std::string,std::string>headers;
};

//请求回应内容
struct HttpResponse {
    int status = 200;
    std::string content_type = "text/plain; charset=utf-8";
    std::string body;
    std::map<std::string, std::string> extra_headers;
};


enum class ReadResult{
    Ok,
    TooLarge,
    Closed,
    Error
};
//读请求的函数
ReadResult read_req(int fd,std::string &raw){

    raw.clear();
    char buf[1024];

    while(1){
        const std::size_t header_end=raw.find("\r\n\r\n");
        if(header_end!=std::string::npos){
            if(header_end +4 >kHeaderlim){
                return ReadResult::TooLarge;
            }
            return ReadResult::Ok;

        }
        if(raw.size()>=kHeaderlim){
            return ReadResult::TooLarge;
        }
        ssize_t n = 0;
        do{
            n = ::recv(fd,buf,sizeof(buf),0);

        }while(n<0&& errno == EINTR);
        
        if(n<0){
            print_errno("recv");
            return ReadResult::Error;
        }

        if(n==0){
            return raw.empty() ?ReadResult::Closed: ReadResult::Error;
        }
        raw.append(buf,static_cast<std::size_t>(n));
    }
}

//读完开始解析请求行

int parse_req_line(const std::string &raw,HttpRequest &req){
    const std::size_t line_end=raw.find("\r\n");
    if(line_end == std::string::npos){
        return 400;
    }
    std::istringstream input(raw.substr(0,line_end));
    std::string extra;
    if(!(input >> req.method >> req.aim >> req.version )){
        return 400;//少于三段
    }
    if(input>>extra){
        return 400;//多余三段
    }
    if(req.version!="HTTP/1.1"){
        return 505;
    }
    return 0;
}

//辅助函数，把请求头内容首位空格去掉
std::string lower_ascii(std::string s)
{
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

std::string trim_ows(const std::string& s)
{
    std::size_t begin = 0;
    while (begin < s.size() && (s[begin] == ' ' || s[begin] == '\t')) {
        ++begin;
    }
    std::size_t end = s.size();
    while (end > begin && (s[end - 1] == ' ' || s[end - 1] == '\t')) {
        --end;
    }
    return s.substr(begin, end - begin);
}

int parse_header(const std::string &raw,HttpRequest &req){
    const std::size_t first_end=raw.find("\r\n");
    if(first_end == std::string::npos){
        return 400;
    }
    std::size_t pos=first_end+2;

    while(1){

        const std::size_t line_end=raw.find("\r\n",pos);
        if(line_end == std::string::npos){
            return 400;
        }
        if(line_end == pos){
            break;
        }
        const std::string line=raw.substr(pos,line_end-pos);
        const std::size_t hua=line.find(":");
        if(hua == std::string::npos||hua == 0){
            return 400;
        }
        const std::string key=line.substr(0,hua);
        if(key.find_first_of(" \t")!=std::string::npos){
            return 400;
        }
        const std::string val=trim_ows(line.substr(hua+1));
        req.headers[lower_ascii(key)]=val;
        pos=line_end+2;


    }
     const auto host = req.headers.find("host");
    if (host == req.headers.end() || host->second.empty()) {
        return 400;
    }

    return 0;


}

//状态码原因处理
std::string reason_phrase(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 431: return "Request Header Fields Too Large";
    case 505: return "HTTP Version Not Supported";
    case 403: return "Forbidden";
    case 500: return "Internal Server Error";
    default: return "Error";
    }
}

//错误回应
HttpResponse error_resp(int status){
    HttpResponse resp;
    resp.status=status;
    resp.body=std::to_string(status) + " " + reason_phrase(status) +"\n";
    if(status==405){
        resp.extra_headers["Allow"]="GET,HEAD";
    }
    return resp;
}

//辅助函数，帮助解码

int hex_value(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool percent_decode(const std::string& input, std::string& output)
{
    output.clear();
    output.reserve(input.size());

    for (std::size_t i = 0; i < input.size(); ++i) {
        const char c = input[i];

        if (c == '%') {
            if (i + 2 >= input.size()) return false;

            const int high = hex_value(input[i + 1]);
            const int low = hex_value(input[i + 2]);
            if (high < 0 || low < 0) return false;

            const char decoded = static_cast<char>((high << 4) | low);
            if (decoded == '\0') return false;

            output.push_back(decoded);
            i += 2;
        } else {
            if (c == '\0') return false;
            output.push_back(c);
        }
    }
    return true;
}

//解析安全URL路径

bool path_is_inside(const fs::path& root, const fs::path& path)
{
    const fs::path relative = path.lexically_relative(root);//root到path的相对路径
    if (relative.empty()) return false;

    for (const fs::path& part : relative) {
        if (part == "..") return false;
    }
    return true;
}

// 返回 0 表示找到了可读的普通文件；否则返回应该回复的 HTTP 状态码
int resolve_static_file(const fs::path& root,
                        const std::string& target,
                        fs::path& result)
{
    const std::size_t query = target.find('?');
    const std::string raw_path = target.substr(0, query);

    std::string decoded;
    if (!percent_decode(raw_path, decoded) ||
        decoded.empty() || decoded.front() != '/') {
        return 400;
    }

    std::size_t first = 0;
    while (first < decoded.size() && decoded[first] == '/') {
        ++first;
    }
    const fs::path relative = decoded.substr(first);

    std::error_code ec;
    fs::path resolved = fs::weakly_canonical(root / relative, ec);
    if (ec) return 404;
    if (!path_is_inside(root, resolved)) return 403;

    fs::file_status st = fs::status(resolved, ec);
    if (ec || !fs::exists(st)) return 404;

    if (fs::is_directory(st)) {
        resolved = fs::weakly_canonical(resolved / "index.html", ec);
        if (ec) return 404;
        if (!path_is_inside(root, resolved)) return 403;

        st = fs::status(resolved, ec);
        if (ec || !fs::exists(st)) return 403;
    }
    if (!fs::is_regular_file(st)) return 403;
    result = resolved;
    return 0;
}

//content type
std::string mime_type(const fs::path& path)
{
    static const std::map<std::string, std::string> types = {
        {".html", "text/html; charset=utf-8"},
        {".css", "text/css; charset=utf-8"},
        {".js", "application/javascript; charset=utf-8"},
        {".json", "application/json; charset=utf-8"},
        {".txt", "text/plain; charset=utf-8"},
        {".png", "image/png"},
        {".jpg", "image/jpeg"},
        {".jpeg", "image/jpeg"},
        {".svg", "image/svg+xml"},
        {".ico", "image/x-icon"},
    };

    const std::string ext = lower_ascii(path.extension().string());
    const auto it = types.find(ext);
    if (it == types.end()) {
        return "application/octet-stream";
    }
    return it->second;
}

HttpResponse route_resp(const HttpRequest &req,const fs::path& root){

    if(req.method != "GET" && req.method!="HEAD"){
        return error_resp(405);
    }
    if(req.aim == "/hello"){
        HttpResponse resp;
        resp.body = "Hello from mini_http!\n";
        return resp;
    }
    fs::path fpath;
    const int res_status = resolve_static_file(root,req.aim,fpath);
    if(res_status!=0){
        return error_resp(res_status);
    }
    std::ifstream file(fpath ,std::ios::binary);
    if(!file){
        return  error_resp(403);
    }
    std::ostringstream content;
    content << file.rdbuf();
    if(file.bad()){
        return error_resp(500);
    }
    HttpResponse resp;
    resp.body=content.str();
    resp.content_type = mime_type(fpath);
    return resp;
}

//统一序列化
std::string build_resp(const HttpResponse& resp,bool have_body){
    std::string out = "HTTP/1.1 " + std::to_string(resp.status) + " "
                    + reason_phrase(resp.status) + "\r\n";

    out += "Content-Type: " + resp.content_type + "\r\n";
    out += "Content-Length: " + std::to_string(resp.body.size()) + "\r\n";
    out += "Connection: close\r\n";

     for (const auto& [key, value] : resp.extra_headers) {
        out += key + ": " + value + "\r\n";
    }

    out += "\r\n";
    if (have_body) {
        out += resp.body;
    }
    return out;

}

//send
bool send_all(int fd,const std::string& data ){
     std::size_t sent = 0;
    while (sent < data.size()) {
        const ssize_t nw = ::send(fd, data.data() + sent,
                                  data.size() - sent, MSG_NOSIGNAL);
        if (nw < 0) {
            if (errno == EINTR) {
                continue;
            }
            print_errno("send");
            return 0;
        }
        if (nw == 0) {
            return 0;
        }
        sent += static_cast<std::size_t>(nw);
    }
    return 1;

}
void send_response(int fd, const HttpResponse& resp, bool have_body)
{
    const std::string bytes = build_resp(resp, have_body);
    (void)send_all(fd, bytes);
}

void handle_cli(int fd,const fs::path& root){
    std::string raw;
    const ReadResult rr = read_req(fd,raw);
    if(rr == ReadResult::Closed){
        std::cout << "客户端发送完整请求前关闭连接" << std:: endl;
        return;
    }
    if(rr == ReadResult::Error){
        return;
    }
    if(rr == ReadResult::TooLarge){
       send_response(fd, error_resp(431), true);
               return;
    }

    //开始解析请求头
    HttpRequest req; 
    const int parse_res=parse_req_line(raw,req);
    if(parse_res!=0){
       send_response(fd, error_resp(parse_res), true);
    return;
    }
    //正确
    std::cout <<"方法："<< req.method << "目标: " <<req.aim<<" 版本：" << req.version<<"\n";

    //请求行解析完毕，开始解析请求头

    const int header_res = parse_header(raw,req);
    if(header_res != 0){
        send_response(fd, error_resp(header_res), req.method != "HEAD");
    return;
    }

    std::cout<<"头部解析条数："<< req.headers.size()<<std::endl;
    for(const auto &[key,val]:req.headers){
        std::cout<<key<<"=["<<val<<"]\n";
    }

    const HttpResponse resp = route_resp(req,root);
    send_response(fd,resp,req.method!="HEAD");


}
}//namespace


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

    //规范路径
    std:: error_code ec;
    const fs::path root_path = fs::canonical(root,ec);
    if(ec || !fs::is_directory(root_path,ec)) {
        std::cerr<< "错误：静态根目录无效： "<< root <<": "
        <<(ec?ec.message():"not a directory" )<<"\n";
        return 1;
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
              << "根目录:   " << root_path.string() << "\n";

    
    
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

            handle_cli(client.get(),root_path);


    }


    return 0;

}
