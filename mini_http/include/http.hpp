#ifndef HTTP_HPP
#define HTTP_HPP

#include <filesystem>
#include <map>
#include <string>

constexpr const char* kVersion = "0.1.0";
constexpr int kDefaultPort = 8080;
constexpr int kMaxRequest = 8192;

struct HttpRequest {
    std::string method;
    std::string aim;
    std::string version;
    std::map<std::string, std::string> headers;
};

struct HttpResponse {
    int status = 200;
    std::string content_type = "text/plain; charset=utf-8";
    std::string body;
    std::map<std::string, std::string> extra_headers;
};

int parse_req_line(const std::string& raw, HttpRequest& req);
int parse_header(const std::string& raw, HttpRequest& req);

HttpResponse error_resp(int status);
HttpResponse route_resp(const HttpRequest& req,
                        const std::filesystem::path& root);
std::string build_resp(const HttpResponse& resp, bool have_body);

#endif