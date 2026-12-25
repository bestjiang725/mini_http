#include<iostream>
#include<cstdlib>
#include<optional>
#include<string>

#include "http.hpp"


namespace {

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

    std::cout << "mini_http " << kVersion << "\n"
              << "监听端口: " << port << "\n"
              << "根目录:   " << root << "\n"
              << "（第 0 天：空壳，还没开始监听）\n";
    return 0;

}
