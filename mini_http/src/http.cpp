#include "http.hpp"

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;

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

bool path_is_inside(const fs::path& root, const fs::path& path)
{
    const fs::path relative = path.lexically_relative(root);
    if (relative.empty()) return false;

    for (const fs::path& part : relative) {
        if (part == "..") return false;
    }
    return true;
}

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

std::string reason_phrase(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 505: return "HTTP Version Not Supported";
    default: return "Error";
    }
}

} // namespace

int parse_req_line(const std::string& raw, HttpRequest& req)
{
    const std::size_t line_end = raw.find("\r\n");
    if (line_end == std::string::npos) {
        return 400;
    }

    std::istringstream input(raw.substr(0, line_end));
    std::string extra;
    if (!(input >> req.method >> req.aim >> req.version)) {
        return 400;
    }
    if (input >> extra) {
        return 400;
    }
    if (req.version != "HTTP/1.1") {
        return 505;
    }
    return 0;
}

int parse_header(const std::string& raw, HttpRequest& req)
{
    const std::size_t first_end = raw.find("\r\n");
    if (first_end == std::string::npos) {
        return 400;
    }

    std::size_t pos = first_end + 2;
    for (;;) {
        const std::size_t line_end = raw.find("\r\n", pos);
        if (line_end == std::string::npos) {
            return 400;
        }
        if (line_end == pos) {
            break;
        }

        const std::string line = raw.substr(pos, line_end - pos);
        const std::size_t colon = line.find(':');
        if (colon == std::string::npos || colon == 0) {
            return 400;
        }

        const std::string key = line.substr(0, colon);
        if (key.find_first_of(" \t") != std::string::npos) {
            return 400;
        }

        const std::string value = trim_ows(line.substr(colon + 1));
        req.headers[lower_ascii(key)] = value;
        pos = line_end + 2;
    }

    const auto host = req.headers.find("host");
    if (host == req.headers.end() || host->second.empty()) {
        return 400;
    }
    return 0;
}

HttpResponse error_resp(int status)
{
    HttpResponse resp;
    resp.status = status;
    resp.body = std::to_string(status) + " " + reason_phrase(status) + "\n";
    if (status == 405) {
        resp.extra_headers["Allow"] = "GET,HEAD";
    }
    return resp;
}

HttpResponse route_resp(const HttpRequest& req, const fs::path& root)
{
    if (req.method != "GET" && req.method != "HEAD") {
        return error_resp(405);
    }
    if (req.aim == "/hello") {
        HttpResponse resp;
        resp.body = "Hello from mini_http!\n";
        return resp;
    }

    fs::path file_path;
    const int resolve_status = resolve_static_file(root, req.aim, file_path);
    if (resolve_status != 0) {
        return error_resp(resolve_status);
    }

    std::ifstream file(file_path, std::ios::binary);
    if (!file) {
        return error_resp(403);
    }

    std::ostringstream content;
    content << file.rdbuf();
    if (file.bad()) {
        return error_resp(500);
    }

    HttpResponse resp;
    resp.body = content.str();
    resp.content_type = mime_type(file_path);
    return resp;
}

std::string build_resp(const HttpResponse& resp, bool have_body)
{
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
