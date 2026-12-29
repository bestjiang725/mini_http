# mini_http

终于做出一个纯自己手搓的小东西了（虽然测试脚本还是ai写的bushi())。虽然很简单很烂，但桥到船头自然直，奥里给干了兄弟们！！！


一个用 C++17 和 CMake 编写的 Linux 静态文件 HTTP/1.1 服务器，支持并发连接、路径安全保护、连接超时和优雅停止。

版本：**1.0.0**

## 功能

- 支持 `GET` 和 `HEAD`
- 从 `www` 读取 HTML、CSS、JS、JSON、文本、PNG、JPEG、SVG、ICO 等文件
- 根据扩展名设置 `Content-Type`，二进制文件按原始字节返回
- `/` 和目录自动返回其中的 `index.html`
- 请求头读取上限为 8192 字节
- 支持 URL 百分号解码，忽略 `?` 后的查询串
- 拒绝 `../`、编码后的 `..`、编码 NUL 和指向根目录外的符号链接
- 固定 4 个工作线程；每条连接有 5 秒 `recv`/`send` 阻塞超时
- `SIGINT`（Ctrl+C）和 `SIGTERM` 会触发优雅停止
- 保留 `GET /hello` 作为固定文本的演示和回归路由

## 环境要求

- Linux 或 WSL2（Ubuntu 24.04 已验证）
- 支持 C++17 的 g++（已验证 g++ 13.3）
- CMake ≥ 3.20
- 测试需要 Python 3（只用标准库，不需要 pip 安装包）

## 构建与运行

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/mini_http -p 8081 -r ./www
```

保持服务器终端运行，另开一个终端测试：

```bash
curl -i http://127.0.0.1:8081/
curl -i http://127.0.0.1:8081/hello.txt
curl -I http://127.0.0.1:8081/hello.txt
curl -i -X POST http://127.0.0.1:8081/
curl -i http://127.0.0.1:8081/no-such
```

命令行选项：

| 选项 | 含义 | 默认值 |
|---|---|---|
| `-p <端口>` | 监听端口（1～65535） | `8080` |
| `-r <目录>` | 静态文件根目录 | `./www` |
| `-h`、`--help` | 显示帮助 | — |

`-r` 指定的目录必须存在；否则程序会在启动时打印错误并以非零码退出。相对路径以启动时的当前目录为基准，`./www` 表示当前目录下的 `www`。

## 测试

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

CTest 会运行 `tests/integration.py`。测试会自己创建临时静态目录并选择空闲端口，不依赖项目里的 `www`。覆盖：

- GET、HEAD、MIME、二进制内容和查询串
- 400、403、404、405、431、505 响应
- 直接路径穿越、编码后的路径穿越和符号链接越界
- 80 个并发请求
- 4 个卡住的连接被 5 秒超时释放
- SIGTERM、SIGINT 优雅退出和立即重启
- 无效根目录启动失败

测试会等进行约 5 秒的超时场景，因此完整运行通常需要 5～6 秒。

## 代码结构

| 文件 | 职责 |
|---|---|
| `include/http.hpp` | HTTP 常量、`HttpRequest`／`HttpResponse` 类型和 HTTP 函数声明 |
| `src/http.cpp` | 请求解析、响应构造、路由、静态文件路径安全、MIME |
| `include/thread_pool.hpp` | 固定大小线程池的声明 |
| `src/thread_pool.cpp` | 线程池、任务队列、条件变量和停止流程 |
| `src/main.cpp` | 命令行、根目录校验、socket 监听、连接超时、信号和主循环 |
| `tests/integration.py` | 端到端集成与安全测试 |
| `www/` | 示例静态文件 |

## 工作流程

1. 主线程用 `poll` 等待监听 socket；收到新连接后 `accept`。
2. 给客户端 fd 设置 5 秒接收／发送超时。
3. 把处理连接的任务提交给 4 个工作线程之一。
4. 工作线程读取请求，解析方法和路径，校验 Host 和请求头。
5. 路径经百分号解码、`weakly_canonical` 规范化、根目录包含检查和目录 `index.html` 处理后，读取文件并设置 MIME。
6. `send` 完整响应后关闭客户端 fd。
7. 收到 `SIGINT` 或 `SIGTERM` 时设置停止标志，主循环退出，线程池停止并 `join`，进程返回 0。

## 已知限制

- 仅支持 HTTP/1.1；不支持 HTTP/1.0、HTTPS 或 HTTP/2。
- 仅支持 GET、HEAD；不支持 POST、请求 body、表单或 CGI。
- 不支持 Keep-Alive；每个响应都发送 `Connection: close` 并关闭连接。
- 不支持 Range 下载、gzip、目录列表、WebSocket 或反向代理。
- 5 秒是单次 `recv`／`send` 的阻塞超时，不是整个请求的总截止时间；若客户端持续以较慢速度发送数据，仍可能长时间占用一个 worker。
- 任务队列没有长度上限；持续大量连接到达时队列会增长。
- 当前只支持 IPv4，没有配置文件、访问日志、认证或 IPv6。

后续可考虑：限制队列长度、增加整体请求截止时间、支持 Keep-Alive 和 IPv6。
