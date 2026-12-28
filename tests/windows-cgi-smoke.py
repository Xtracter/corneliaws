"""Native Windows CGI integration test. Run in Windows console:
py -3 tests/windows-cgi-smoke.py [--tls]
TLS needs openssl.exe in PATH and the corresponding DLLs beside the executable.
The test uses a temporary document root/config/CGI directory.
"""
import argparse
import concurrent.futures
import http.client
import os
from pathlib import Path
import shutil
import signal
import socket
import ssl
import sys
import subprocess
import tempfile
import time

from windows_fixture_config import windows_fixture_config

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--tls", action="store_true")
args = parser.parse_args()
if os.name != "nt":
    raise SystemExit("Run in a real Windows console.")
exe = ROOT / "bin" / ("cornelia_tls.exe" if args.tls else "cornelia_d.exe")
fixture = ROOT / "tests" / "cgi-fixture.cgi"
if not exe.exists() or not fixture.exists():
    raise SystemExit("Install the preview or build http/tls and cgi-test first.")

with tempfile.TemporaryDirectory(prefix="CorneliaCGI-") as directory:
    home = Path(directory)
    for folder in ("conf", "log", "www", "cgi-bin", "cert"):
        (home / folder).mkdir()
    (home / "www/index.html").write_bytes(b"STATIC\n")
    (home / "www/source.php").write_bytes(b"<?php /* never serve */ ?>")
    shutil.copyfile(fixture, home / "cgi-bin/fixture.cgi")
    shutil.copyfile(fixture, home / "www/fixture.cgi")  # must not execute/serve
    shutil.copyfile(fixture, home / "outside.cgi")
    os.link(home / "outside.cgi", home / "cgi-bin/hardlink.cgi")
    (home / "cgi-bin/not-executable.cgi").write_text("not a PE file")
    try:
        os.symlink(home / "outside.cgi", home / "cgi-bin/symlink.cgi")
        symlink_test = True
    except OSError:
        symlink_test = False
        print("Symlink test skipped (no Windows symlink permission).")
    # Explicitly map an interpreter path containing spaces, without a shell.
    # Python executable runs the script and uses the same CGI environment.
    interpreter = Path(os.path.abspath(sys.executable))
    conf = home / "conf/corny-windows.conf"
    # Only the native executables and the test runner's Python are mapped.
    # In particular, PHP is deliberately unmapped for /source.php below.
    conf.write_text(windows_fixture_config(
        ".cgi=[native]", ".exe=[native]", f".py={interpreter.as_posix()}"
    ), encoding="utf-8")
    (home / "cgi-bin/interpreter.py").write_text(
        "import os,sys\n"
        "sys.stdout.buffer.write(b'Content-Type: text/plain\\r\\n\\r\\n')\n"
        "sys.stdout.buffer.write(os.environ.get('QUERY_STRING','').encode())\n"
    )
    # Exercise interpreter routing under www without installing PHP in CI.
    (home / "www/sub").mkdir()
    web_script = (
        "import os,sys\n"
        "out = sys.stdout.buffer\n"
        "out.write(b'Content-Type: application/octet-stream\\r\\n\\r\\n')\n"
        "for key in ('SCRIPT_NAME', 'REQUEST_URI', 'REQUEST_METHOD', 'QUERY_STRING'):\n"
        "    out.write(os.environ[key].encode('ascii') + b'\\n')\n"
        "out.write(sys.stdin.buffer.read())\n"
    )
    (home / "www/interpreter.py").write_text(web_script, encoding="ascii")
    (home / "www/sub/interpreter.py").write_text(web_script, encoding="ascii")
    (home / "outside.py").write_text(web_script, encoding="ascii")
    os.link(home / "outside.py", home / "www/linked.py")
    env = dict(os.environ, CORNELIA_HOME=str(home), CORNY_TEST_SECRET="must-not-leak")
    if args.tls:
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                        "-nodes", "-days", "1", "-subj", "/CN=localhost",
                        "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
                        "-keyout", str(home / "cert/windows-key.pem"),
                        "-out", str(home / "cert/windows-cert.pem")], check=True)
        context = ssl.create_default_context(cafile=str(home / "cert/windows-cert.pem"))

    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]

    process = subprocess.Popen(
        [str(exe), "-tls" if args.tls else "-http",
         "-tls_p" if args.tls else "-p", str(port)],
        cwd=home, env=env, creationflags=subprocess.CREATE_NEW_PROCESS_GROUP
    )

    def connection():
        if args.tls:
            return http.client.HTTPSConnection("127.0.0.1", port, timeout=30, context=context)
        return http.client.HTTPConnection("127.0.0.1", port, timeout=30)

    def check(method, target, status, expected=None, body=None, headers=None):
        con = connection()
        try:
            con.request(method, target, body=body,
                        headers={"Connection": "close", **(headers or {})})
            resp = con.getresponse()
            data = resp.read()
            assert resp.status == status, (method, target, resp.status, data[:200])
            if expected is not None:
                assert data == expected, (method, target, len(data), data[:200])
            return data, resp.getheaders()
        finally:
            con.close()

    cgi = "/cgi-bin/fixture.cgi?"
    try:
        for i in range(100):
            if process.poll() is not None:
                raise RuntimeError(f"Server exited: {process.returncode}")
            try:
                # Probe HTTP(S) properly rather than sending bare TCP to TLS.
                check("GET", "/", 200)
                break
            except OSError:
                time.sleep(.1)
        else:
            raise TimeoutError("Server never began listening")

        data, _ = check("GET", cgi+"env&x=%2B", 200, headers={
            "X-Test": "hello", "Cookie": "example=123", "Proxy": "must-not-leak",
            "Authorization": "Basic must-not-leak"})
        values = dict(line.split(b"=", 1) for line in data.splitlines())
        assert values[b"REQUEST_METHOD"] == b"GET"
        assert values[b"QUERY_STRING"] == b"env&x=%2B"
        assert values[b"REQUEST_URI"] == b"/cgi-bin/fixture.cgi?env&x=%2B"
        assert values[b"HTTP_X_TEST"] == b"hello"
        assert values[b"HTTP_COOKIE"] == b"example=123"
        assert values[b"REMOTE_ADDR"] == b"127.0.0.1"
        assert values[b"SERVER_PORT"] == str(port).encode()
        assert values[b"HTTPS"] == (b"on" if args.tls else b"off")
        assert values[b"HTTP_PROXY"] == values[b"HTTP_AUTHORIZATION"] == values[b"CORNY_TEST_SECRET"] == b""

        # Explicit interpreter execution (no cmd.exe, no shell expansion).
        check("GET", "/cgi-bin/interpreter.py?hello=%26", 200, b"hello=%26")
        # Web-root scripts, nested paths and binary POST use the same CGI
        # framing and environment; native executables stay in /cgi-bin.
        for script in ("/interpreter.py", "/sub/interpreter.py"):
            target = script + "?hello=%26"
            prefix = script.encode("ascii") + b"\n" + target.encode("ascii") + b"\n"
            check("GET", target, 200, prefix + b"GET\nhello=%26\n")
            binary_in = b"\x00test\r\n\xff"
            check("POST", target, 200, prefix + b"POST\nhello=%26\n" + binary_in,
                  body=binary_in, headers={"Content-Type": "application/octet-stream"})
            check("HEAD", target, 200, b"")
            check("OPTIONS", target, 204, b"")
        check("GET", "/linked.py", 403)
        check("GET", "/sub/missing.py", 404)
        payload = (bytes(range(256)) * 3000)  # 768 KiB, including NUL and Ctrl-Z
        check("POST", cgi+"echo", 200, payload, body=payload,
              headers={"Content-Type": "application/octet-stream"})
        check("POST", cgi+"early", 200, b"A"*(256*1024)+payload, body=payload)
        check("POST", cgi+"ignore", 200, b"ignored input", body=payload)

        # Real Expect: 100-continue handshake: do not send body until interim.
        raw = socket.create_connection(("127.0.0.1", port), timeout=30)
        if args.tls:
            raw = context.wrap_socket(raw, server_hostname="localhost")
        with raw:
            raw.sendall((f"POST {cgi}echo HTTP/1.1\r\nHost: localhost\r\n"
                         "Content-Length: 4\r\nExpect: 100-continue\r\n"
                         "Connection: close\r\n\r\n").encode())
            with raw.makefile("rb") as stream:
                assert stream.readline().startswith(b"HTTP/1.1 100 ")
                assert stream.readline() == b"\r\n"
            raw.sendall(b"\0a\r\n")
            response = http.client.HTTPResponse(raw, method="POST")
            response.begin()
            assert response.status == 200 and response.read() == b"\0a\r\n"

        # CGI output controls status and cookies, not HTTP framing.
        binary = b"\0\x1a\xff\r\n"
        data, headers = check("GET", cgi+"headers", 201, binary)
        assert [v for k,v in headers if k.lower() == "set-cookie"] == ["a=1","b=2"]
        assert [v for k,v in headers if k.lower() == "content-length"] == ["5"]
        assert not any(k.lower() == "x-ignore" for k,v in headers)
        _, headers = check("HEAD", cgi+"headers", 201, b"")
        assert [v for k,v in headers if k.lower() == "content-length"] == ["5"]
        check("GET", cgi+"redirect", 302, b"redirect")
        _, headers = check("GET", cgi+"empty", 204, b"")
        assert not any(k.lower() == "content-length" for k,v in headers)
        check("GET", cgi+"reset", 205, b"")
        check("GET", cgi+"stderr", 200, b"stdout only")
        assert b"Cornelia CGI fixture stderr marker" in (home/"log/cgi-error.log").read_bytes()

        con = connection()
        try:
            con.request("GET", cgi+"headers")
            response = con.getresponse()
            assert response.status == 201 and response.read() == binary
            original = con.sock
            assert original is not None
            con.request("GET", "/index.html")
            response = con.getresponse()
            assert response.status == 200 and response.read() == b"STATIC\n"
            assert con.sock is original
        finally:
            con.close()

        for method, target, status in [
            ("GET", cgi+"malformed", 502), ("GET", cgi+"transfer", 502),
            ("GET", cgi+"exit", 502), ("GET", cgi+"oversize", 502),
            ("GET", "/cgi-bin/not-executable.cgi", 502),
            ("GET", "/cgi-bin/missing.cgi", 404),
            ("GET", "/cgi-bin/hardlink.cgi", 403),
            ("GET", "/cgi-bin/../outside.cgi", 400),
            ("GET", "/fixture.cgi", 403), ("GET", "/source.php", 403),
            ("DELETE", cgi+"env", 405), ("POST", "/index.html", 405),
            ("OPTIONS", cgi+"env", 204),
        ]:
            check(method, target, status)
        if symlink_test:
            check("GET", "/cgi-bin/symlink.cgi", 403)
        # Do not race a server that rejects the length and closes before
        # reading the payload. Expect lets us verify the final 413 directly.
        raw = socket.create_connection(("127.0.0.1", port), timeout=30)
        if args.tls:
            raw = context.wrap_socket(raw, server_hostname="localhost")
        with raw:
            raw.sendall((f"POST {cgi}echo HTTP/1.1\r\nHost: localhost\r\n"
                         "Content-Length: 2097153\r\nExpect: 100-continue\r\n"
                         "Connection: close\r\n\r\n").encode())
            response = http.client.HTTPResponse(raw, method="POST")
            response.begin()
            assert response.status == 413
            response.read()
        start = time.monotonic()
        check("GET", cgi+"timeout", 504)
        assert 12 <= time.monotonic()-start < 30

        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            list(pool.map(lambda i: check("POST", cgi+"echo", 200, bytes([i])*10000,
                                          body=bytes([i])*10000), range(16)))
        print("PASS: native CGI, binary pipes, clean environment, HTTP framing, "
              "interpreter, timeout, output cap, path isolation, concurrency.")
    finally:
        if process.poll() is None:
            try:
                process.send_signal(signal.CTRL_BREAK_EVENT)
                process.wait(timeout=10)
            except (OSError, subprocess.TimeoutExpired):
                process.terminate()
                process.wait(timeout=10)
                raise RuntimeError("Console shutdown failed; test used forced termination.")
            assert process.returncode == 0, process.returncode
            print("PASS: console shutdown")
