#!/usr/bin/env python3
"""Optional local smoke test; requires Python 3 (and openssl CLI for --tls)."""
import argparse
import http.client
import os
from pathlib import Path
import shutil
import signal
import socket
import ssl
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
BODY = b"Cornelia Linux smoke test\n"


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def test(binary, tls, listing):
    with tempfile.TemporaryDirectory(prefix="cornelia-smoke-") as tmp:
        home = Path(tmp)
        (home / "www").mkdir()
        (home / "log").mkdir()
        (home / "www/index.html").write_bytes(BODY)
        (home / "www/empty").mkdir()
        (home / "www/sub").mkdir()
        (home / "www/sub/index.html").write_bytes(BODY)
        shutil.copytree(ROOT / "conf", home / "conf")
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        cert, key = home / "cert.pem", home / "key.pem"
        ctx = None
        if tls:
            subprocess.run(
                ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                 "-days", "1", "-subj", "/CN=localhost",
                 "-addext", "subjectAltName=DNS:localhost",
                 "-keyout", str(key), "-out", str(cert)],
                check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            ctx = ssl.create_default_context(cafile=str(cert))
        cfg = home / "conf/corny.conf"
        cfg.write_text(f"""[server_conf]
server.name=Cornelia test
server.port={port}
server.tls.port={port}
server.ssl.port=8444
server.www_root=www
server.default_page=index.html
server.cgi-bin=/cgi-bin/
server.allow_dir_listning={'yes' if listing else 'no'}
server.max.keep_alive.requests=200
server.keep_alive.timeout=500000
server.max_post_data=2048000
server.allow.http.put=no
server.allow.http.delete=no
server.rest.path=/rest/
server.logfile=log/corny.log
server.tls.certcrt={cert}
server.tls.keycrt={key}
[server_conf]
[content_type_conf]
.html=text/html
[content_type_conf]
""")
        env = os.environ.copy()
        env["CORNELIA_HOME"] = str(home)
        env["LD_LIBRARY_PATH"] = str(ROOT / "openssl") + (
            ":" + env["LD_LIBRARY_PATH"] if env.get("LD_LIBRARY_PATH") else ""
        )

        def connect():
            if tls:
                return http.client.HTTPSConnection("localhost", port, timeout=3, context=ctx)
            return http.client.HTTPConnection("127.0.0.1", port, timeout=3)

        def request(method, path, status, expected=None):
            c = connect()
            try:
                c.request(method, path, headers={"Connection": "close"})
                r = c.getresponse()
                body = r.read()
                require(r.status == status, f"{method} {path}: {r.status} != {status}")
                if expected is not None:
                    require(body == expected, f"{method} {path}: unexpected body")
                if method == "HEAD":
                    require(not body, f"HEAD {path}: unexpected response body")
                return r.getheader("Content-Length")
            finally:
                c.close()

        with (home / "server.log").open("wb") as log:
            proc = subprocess.Popen(
                [str(binary), "-tls" if tls else "-http", "-c", str(cfg)],
                cwd=home, env=env, stdout=log, stderr=log, start_new_session=True,
            )
            try:
                for _ in range(100):
                    require(proc.poll() is None, "Server exited at startup")
                    try:
                        with socket.create_connection(("127.0.0.1", port), timeout=.1):
                            pass
                        break
                    except OSError:
                        time.sleep(.025)
                else:
                    raise AssertionError("Server did not start")
                for path in ("/", "/index.html", "/sub", "/sub/"):
                    request("GET", path, 200, BODY)
                require(request("HEAD", "/index.html", 200, b"") == str(len(BODY)),
                        "Incorrect HEAD Content-Length")
                for path in ("/missing.html", "/missing/", "/index.html/child", "/sub/missing"):
                    request("GET", path, 404)
                    request("HEAD", path, 404, b"")
                request("GET", "/empty/", 200 if listing else 403)
                # HTTP and HTTPS keep-alive must reuse the actual socket, not reconnect.
                c = connect()
                try:
                    first_socket = None
                    for _ in range(3):
                        c.request("GET", "/index.html", headers={"Connection": "keep-alive"})
                        r = c.getresponse()
                        require(r.status == 200 and r.read() == BODY, "Keep-alive response")
                        require(c.sock is not None, "Unexpected connection close")
                        if first_socket is None:
                            first_socket = c.sock
                        else:
                            require(c.sock is first_socket, "Connection was replaced")
                finally:
                    c.close()
            finally:
                if proc.poll() is None:
                    os.killpg(proc.pid, signal.SIGTERM)
                    try:
                        proc.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        os.killpg(proc.pid, signal.SIGKILL)
                        proc.wait()
            require(proc.returncode == 0, f"Shutdown returned {proc.returncode}")
        print(f"PASS: {'HTTPS' if tls else 'HTTP'}, directory listing {'on' if listing else 'off'}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tls", action="store_true", help="Test HTTPS instead of HTTP")
    parser.add_argument("--binary", type=Path, default=None)
    args = parser.parse_args()
    binary = args.binary or ROOT / "bin" / ("cornelia_tls" if args.tls else "cornelia_d")
    for listing in (False, True):
        test(binary.resolve(), args.tls, listing)


if __name__ == "__main__":
    main()
