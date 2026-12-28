"""Run from the repo on Windows: py -3 tests/windows-smoke.py [--tls].
Uses temporary site/config files; does not modify the real Cornelia config.
TLS requires openssl.exe in PATH and the corresponding DLLs beside the exe.
"""
import argparse
import concurrent.futures
import http.client
import os
from pathlib import Path
import signal
import socket
import ssl
import subprocess
import tempfile
import time

from windows_fixture_config import windows_fixture_config

ROOT = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--tls", action="store_true")
args = parser.parse_args()
if os.name != "nt":
    raise SystemExit("Run this smoke test in a real Windows console.")

with tempfile.TemporaryDirectory(prefix="CorneliaSmoke-") as directory:
    home = Path(directory)
    for folder in ("conf", "log", "www", "www/admin", "www/rest", "www/sub", "cert"):
        (home / folder).mkdir()
    # Deliberately leave PHP (and other interpreters) unmapped: static
    # serving must reject script source rather than expose it or execute it.
    (home / "conf/corny-windows.conf").write_text(
        windows_fixture_config(), encoding="utf-8"
    )
    (home / "www/index.html").write_bytes(b"Hello Cornelia!\n")
    (home / "www/data.json").write_bytes(b'{"hello":"world"}')
    (home / "www/sub/index.html").write_bytes(b"Subdirectory\n")
    (home / "www/admin/index.html").write_bytes(b"Private")
    (home / "www/rest/index.html").write_bytes(b"Private")
    (home / "www/test.php").write_bytes(b"PHP source must not be sent")
    (home / "private.txt").write_bytes(b"Outside root")
    os.link(home / "private.txt", home / "www/hardlink.txt")
    try:
        os.symlink(home / "private.txt", home / "www/escape.txt")
        symlink_test = True
    except OSError:
        symlink_test = False
        print("Symlink test skipped: Windows needs Developer Mode or permission.")
    env = dict(os.environ, CORNELIA_HOME=str(home))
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

    exe = ROOT / "bin" / ("cornelia_tls.exe" if args.tls else "cornelia_d.exe")
    if not exe.exists():
        raise SystemExit("Build or install the corresponding executable first.")
    command = [str(exe), "-tls" if args.tls else "-http",
               "-tls_p" if args.tls else "-p", str(port)]
    process = subprocess.Popen(command, cwd=home, env=env,
                               creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
    def connection():
        if args.tls:
            return http.client.HTTPSConnection("127.0.0.1", port,
                                               timeout=10, context=context)
        return http.client.HTTPConnection("127.0.0.1", port, timeout=10)
    def check(method, path, expected, body=None, request_body=None):
        con = connection()
        try:
            con.request(method, path, body=request_body, headers={"Connection": "close"})
            response = con.getresponse()
            data = response.read()
            assert response.status == expected, (method, path, response.status, data)
            if body is not None:
                assert data == body, (method, path, data)
        finally:
            con.close()

    try:
        for attempt in range(100):
            if process.poll() is not None:
                raise RuntimeError(f"Server exited: {process.returncode}")
            try:
                # A real TLS request avoids a spurious handshake-EOF log.
                check("GET", "/", 200, b"Hello Cornelia!\n")
                break
            except OSError:
                time.sleep(.1)
        else:
            raise TimeoutError("Server never began listening")

        con = connection()
        try:
            con.request("GET", "/")
            response = con.getresponse()
            assert response.status == 200 and response.read() == b"Hello Cornelia!\n"
            original = con.sock
            assert original is not None
            con.request("HEAD", "/data.json")
            response = con.getresponse()
            assert response.status == 200 and response.read() == b""
            assert int(response.getheader("Content-Length")) == len(b'{"hello":"world"}')
            assert con.sock is original, "Connection was not reused"
            con.request("GET", "/data.json", headers={"Connection": "close"})
            response = con.getresponse()
            assert response.status == 200 and response.read() == b'{"hello":"world"}'
            assert con.sock is None
        finally:
            con.close()

        for method, path, expected in [
            ("GET", "/sub/", 200), ("GET", "/missing.txt", 404),
            ("GET", "/ADMIN/index.html", 401), ("GET", "/rest/index.html", 401),
            ("GET", "/test.php", 403), ("GET", "/hardlink.txt", 403),
            ("GET", "/../private.txt", 400), ("GET", "/%2e%2e/private.txt", 400),
            ("GET", "/data.json:secret", 400), ("GET", "/CON.txt", 400),
            ("GET", "/data.json.", 400), ("PUT", "/data.json", 405),
            ("OPTIONS", "/", 204),
        ]:
            check(method, path, expected)
        if symlink_test:
            check("GET", "/escape.txt", 403)
        # Small body already sent: unread bytes must not cut off the error.
        for method, status in (("POST", 405), ("PUT", 405), ("GET", 400)):
            expected = b"405 Method Not Allowed\n" if status == 405 else b"400 Bad Request\n"
            for payload in (b"no", b"x" * 32768):
                check(method, "/data.json", status, expected, request_body=payload)
        # A rejecting handler does not send 100 Continue or wait for the body.
        con = connection()
        try:
            con.putrequest("POST", "/data.json")
            con.putheader("Content-Length", "4")
            con.putheader("Expect", "100-continue")
            con.endheaders()
            response = con.getresponse()
            assert response.status == 405 and response.read() == b"405 Method Not Allowed\n"
        finally:
            con.close()
        print("PASS: complete error responses for already-sent and withheld rejected bodies")
        assert (home / "www/data.json").read_bytes() == b'{"hello":"world"}'
        with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
            list(pool.map(lambda _: check("GET", "/data.json", 200, b'{"hello":"world"}'), range(16)))
        print("PASS: HTTP methods, two requests on one socket, protected paths, "
              "static allowlist, path checks, concurrent workers.")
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
