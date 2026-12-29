#!/usr/bin/env python3

import concurrent.futures
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]


def wait_until_ready(port, proc):
    for _ in range(60):
        if proc.poll() is not None:
            err = proc.stderr.read().decode("utf-8", "replace")
            raise RuntimeError(f"server exited early ({proc.returncode}): {err}")
        try:
            with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                return
        except OSError:
            time.sleep(0.05)
    raise RuntimeError("server did not become ready")


def recv_all(sock, timeout):
    sock.settimeout(timeout)
    out = b""
    while True:
        try:
            part = sock.recv(65536)
        except socket.timeout:
            break
        if not part:
            break
        out += part
    return out


def roundtrip(port, payload, timeout=2.0):
    with socket.create_connection(("127.0.0.1", port), timeout=2.0) as sock:
        sock.sendall(payload)
        return recv_all(sock, timeout)


def request(port, method, target, headers=(), timeout=2.0):
    head = f"{method} {target} HTTP/1.1\r\nHost: localhost\r\n"
    for name, value in headers:
        head += f"{name}: {value}\r\n"
    return roundtrip(port, (head + "\r\n").encode("ascii"), timeout)


def parse_response(raw):
    idx = raw.find(b"\r\n\r\n")
    assert idx != -1, raw[:300]
    lines = raw[:idx].decode("latin1").split("\r\n")
    status = int(lines[0].split(" ", 2)[1])
    headers = {}
    for line in lines[1:]:
        name, sep, value = line.partition(":")
        assert sep, line
        headers[name.strip().lower()] = value.strip()
    return status, headers, raw[idx + 4 :]


def stop_with_signal(proc, sig):
    began = time.monotonic()
    proc.send_signal(sig)
    try:
        returncode = proc.wait(timeout=3)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        raise AssertionError(f"server did not stop after {sig.name}")
    elapsed = time.monotonic() - began
    stderr = proc.stderr.read().decode("utf-8", "replace")
    proc.stderr.close()
    return returncode, elapsed, stderr


def fail_on_sanitizer_output(stderr):
    markers = ("AddressSanitizer", "LeakSanitizer", "runtime error:")
    for marker in markers:
        if marker in stderr:
            print(stderr)
            raise AssertionError(f"sanitizer reported: {marker}")


def main():
    if len(sys.argv) != 2:
        print("usage: integration.py /path/to/mini_http", file=sys.stderr)
        return 2

    binary = str(Path(sys.argv[1]).resolve())
    port = free_port()

    with tempfile.TemporaryDirectory(prefix="mini_http_integration_") as tmp:
        base = Path(tmp)
        root = base / "www"
        (root / "sub").mkdir(parents=True)
        (root / "empty").mkdir()

        index_body = (
            b"<!doctype html><meta charset=\"utf-8\">"
            b"<title>mini_http day 3</title><h1>static index</h1>\n"
        )
        css_body = b"body { color: #234; }\n"
        hello_body = b"Hello static file!\n"
        sub_body = b"<!doctype html><h1>sub index</h1>\n"
        image_body = b"\x89PNG\r\n\x1a\n" + bytes(range(64))
        binary_body = bytes(range(256)) * 4
        space_body = b"filename with a space\n"

        (root / "index.html").write_bytes(index_body)
        (root / "style.css").write_bytes(css_body)
        (root / "hello.txt").write_bytes(hello_body)
        (root / "sub" / "index.html").write_bytes(sub_body)
        (root / "pic.png").write_bytes(image_body)
        (root / "sample.bin").write_bytes(binary_body)
        (root / "a b.txt").write_bytes(space_body)
        (base / "secret.txt").write_bytes(b"TOP SECRET")
        (root / "leak.txt").symlink_to(base / "secret.txt")

        proc = None
        results = []
        try:
            proc = subprocess.Popen(
                [binary, "-p", str(port), "-r", str(root)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
            )
            wait_until_ready(port, proc)

            def check(name, raw, status, body=None, content_type=None, has_body=True):
                actual, headers, got = parse_response(raw)
                assert actual == status, (name, actual, raw[:300])
                assert headers.get("connection", "").lower() == "close", (name, headers)
                length = int(headers.get("content-length", "-1"))
                if has_body:
                    assert length == len(got), (name, headers, len(got))
                if body is not None:
                    assert got == body, (name, got[:120], body[:120])
                if content_type is not None:
                    assert headers.get("content-type") == content_type, (name, headers)
                results.append((name, actual))
                return headers, got

            html_type = "text/html; charset=utf-8"
            text_type = "text/plain; charset=utf-8"
            css_type = "text/css; charset=utf-8"

            check("GET /", request(port, "GET", "/"), 200, index_body, html_type)
            headers, _ = check(
                "HEAD /",
                request(port, "HEAD", "/"),
                200,
                b"",
                html_type,
                has_body=False,
            )
            assert int(headers["content-length"]) == len(index_body)
            check("GET /index.html", request(port, "GET", "/index.html"), 200, index_body, html_type)
            check("GET /style.css", request(port, "GET", "/style.css"), 200, css_body, css_type)
            check("GET /hello.txt", request(port, "GET", "/hello.txt"), 200, hello_body, text_type)
            check("GET /sub", request(port, "GET", "/sub"), 200, sub_body, html_type)
            check("GET /sub/", request(port, "GET", "/sub/"), 200, sub_body, html_type)
            check("GET /pic.png", request(port, "GET", "/pic.png"), 200, image_body, "image/png")
            check(
                "GET binary",
                request(port, "GET", "/sample.bin"),
                200,
                binary_body,
                "application/octet-stream",
            )
            headers, _ = check(
                "HEAD binary",
                request(port, "HEAD", "/sample.bin"),
                200,
                b"",
                "application/octet-stream",
                has_body=False,
            )
            assert int(headers["content-length"]) == len(binary_body)
            check("query ignored", request(port, "GET", "/index.html?x=1"), 200, index_body, html_type)
            check("percent-decoded space", request(port, "GET", "/a%20b.txt"), 200, space_body, text_type)
            check(
                "GET /hello retained",
                request(port, "GET", "/hello"),
                200,
                b"Hello from mini_http!\n",
                text_type,
            )
            check("bad percent", request(port, "GET", "/bad%ZZ"), 400)
            check("encoded NUL", request(port, "GET", "/%00"), 400)
            check("direct traversal", request(port, "GET", "/../secret.txt"), 403)
            check("encoded traversal", request(port, "GET", "/%2e%2e/secret.txt"), 403)
            check("nested traversal", request(port, "GET", "/sub/../../secret.txt"), 403)
            check("symlink escape", request(port, "GET", "/leak.txt"), 403)
            check("directory without index", request(port, "GET", "/empty/"), 403)
            check("missing file", request(port, "GET", "/no-such.txt"), 404)
            headers, _ = check("POST /", request(port, "POST", "/"), 405)
            allowed = {item.strip() for item in headers.get("allow", "").split(",")}
            assert allowed == {"GET", "HEAD"}, headers
            check(
                "HTTP/1.0",
                roundtrip(port, b"GET / HTTP/1.0\r\nHost: localhost\r\n\r\n"),
                505,
            )
            check("missing Host", roundtrip(port, b"GET / HTTP/1.1\r\n\r\n"), 400)
            check(
                "double encoding is not decoded twice",
                request(port, "GET", "/%252e%252e/secret.txt"),
                404,
            )
            check("server alive after errors", request(port, "GET", "/hello.txt"), 200, hello_body, text_type)
            assert len(results) == 26, len(results)
            print("PASS 26 HTTP and path-safety checks")

            def concurrent_one(_):
                raw = request(port, "GET", "/hello.txt")
                return parse_response(raw)[0]

            with concurrent.futures.ThreadPoolExecutor(max_workers=16) as executor:
                statuses = list(executor.map(concurrent_one, range(80)))
            assert statuses == [200] * 80, statuses
            print("PASS 80 concurrent requests: 80 x 200")

            slow = []
            for _ in range(4):
                sock = socket.create_connection(("127.0.0.1", port), timeout=2.0)
                sock.sendall(b"GET / HTTP/1.1\r\nHost: x\r\n")
                slow.append(sock)
            time.sleep(0.2)
            began = time.monotonic()
            raw = request(port, "GET", "/hello.txt", timeout=10.0)
            timeout_elapsed = time.monotonic() - began
            assert parse_response(raw)[0] == 200, raw[:200]
            assert 4.0 <= timeout_elapsed <= 8.0, timeout_elapsed
            for sock in slow:
                sock.close()
            print("PASS 4 stalled connections timed out in %.2fs" % timeout_elapsed)

            returncode, elapsed, stderr = stop_with_signal(proc, signal.SIGTERM)
            fail_on_sanitizer_output(stderr)
            assert returncode == 0 and elapsed < 1.5, (returncode, elapsed)
            print("PASS SIGTERM graceful exit code=0 elapsed=%.3fs" % elapsed)
            proc = None

            proc = subprocess.Popen(
                [binary, "-p", str(port), "-r", str(root)],
                stdout=subprocess.DEVNULL,
                stderr=subprocess.PIPE,
            )
            wait_until_ready(port, proc)
            assert parse_response(request(port, "GET", "/hello.txt"))[0] == 200
            returncode, elapsed, stderr = stop_with_signal(proc, signal.SIGINT)
            fail_on_sanitizer_output(stderr)
            assert returncode == 0 and elapsed < 1.5, (returncode, elapsed)
            print("PASS restart and SIGINT graceful exit code=0 elapsed=%.3fs" % elapsed)
            proc = None
        finally:
            if proc is not None and proc.poll() is None:
                proc.kill()
                proc.wait()

        missing = subprocess.run(
            [binary, "-p", str(port), "-r", str(base / "does-not-exist")],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=2,
        )
        assert missing.returncode != 0, missing
        print("PASS invalid root exits non-zero")

    print("PASS integration test")
    return 0


if __name__ == "__main__":
    sys.exit(main())
