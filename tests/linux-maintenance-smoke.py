"""Linux static-file and directory-listing regression tests.

Build with make all. Run: python3 tests/linux-maintenance-smoke.py [--tls]
Optional: --exe bin/cornelia-asan to test an instrumented build.
The server uses a temporary site and ephemeral port. No real site is modified.
"""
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

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--tls", action="store_true")
parser.add_argument("--exe", default=None)
args = parser.parse_args()
if os.name != "posix":
    raise SystemExit("This suite covers the Linux directory-listing implementation.")
exe = Path(args.exe or ("bin/cornelia_tls" if args.tls else "bin/cornelia_d"))
if not exe.is_absolute():
    exe = root / exe

with tempfile.TemporaryDirectory(prefix="cornelia-maintenance-") as tmp:
    home = Path(tmp)
    for folder in ("conf", "log", "cert", "www", "www/list", "www/list/folder", "alternate"):
        (home / folder).mkdir()
    for name in ("401.txt", "403.txt", "404.txt", "500.txt", "Access-Control-Allow.txt"):
        shutil.copyfile(root / "conf" / name, home / "conf" / name)
    (home / "stat").write_text("running")
    (home / "www/index.html").write_bytes(b"main site")
    (home / "alternate/index.html").write_bytes(b"virtual site")
    (home / "www/readme").write_bytes(b"no extension")
    (home / "www/example.backup.txt").write_bytes(b"last extension")
    filename = "report." + "archive" * 10
    (home / "www" / filename).write_bytes(b"long extension")
    for number in range(80):
        (home / "www/list" / f"report-{number:03}.txt").write_text("report")
    (home / "www/list" / "notes & references.txt").write_text("ordinary text")
    if args.tls:
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                        "-nodes", "-days", "1", "-subj", "/CN=localhost",
                        "-keyout", str(home / "cert/key.pem"),
                        "-out", str(home / "cert/cert.pem")],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    (home / "conf/corny.conf").write_text(
        "[server_conf]\nserver.name=CorneliaMaintenance\nserver.www_root=www\n"
        "server.default_page=index.html\nserver.allow_dir_listning=yes\n"
        "server.keep_alive.timeout=2000000\nserver.max.keep_alive.requests=10\n"
        "server.max_post_data=2097152\nserver.tls.certcrt=cert/cert.pem\n"
        "server.tls.keycrt=cert/key.pem\n[server_conf]\n"
        "[content_type_conf]\n.html=text/html\n.txt=text/plain\n[content_type_conf]\n"
        "[virtual_hosts]\ndemo.local/alternate\n[virtual_hosts]\n"
    )
    with socket.socket() as reserve:
        reserve.bind(("127.0.0.1", 0))
        port = reserve.getsockname()[1]
    env = dict(os.environ, CORNELIA_HOME=tmp,
               LD_LIBRARY_PATH=f"{root}/openssl:{root}/libz:" + os.environ.get("LD_LIBRARY_PATH", ""))
    cmd = [str(exe), "-tls" if args.tls else "-http",
           "-tsl_p" if args.tls else "-p", str(port)]
    with (home / "server.log").open("w+") as log:
        proc = subprocess.Popen(cmd, cwd=home, env=env, stdout=log, stderr=log,
                                start_new_session=True)
        try:
            for _ in range(100):
                if proc.poll() is not None:
                    raise RuntimeError("Server exited during startup")
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=.2):
                        pass
                    break
                except OSError:
                    time.sleep(.05)
            else:
                raise RuntimeError("Server startup timed out")

            def request(path, method="GET", host="localhost"):
                if args.tls:
                    con = http.client.HTTPSConnection("localhost", port, timeout=5,
                          context=ssl.create_default_context(cafile=str(home / "cert/cert.pem")))
                else:
                    con = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                try:
                    con.request(method, path, headers={"Host": host, "Connection": "close"})
                    response = con.getresponse()
                    return response.status, dict(response.getheaders()), response.read()
                finally:
                    con.close()

            assert request("/index.html")[2] == b"main site"
            assert request("/index.html", host="demo.local")[2] == b"virtual site"
            assert request("/index.html", host="DEMO.LOCAL")[2] == b"virtual site"
            assert request("/readme")[2] == b"no extension"
            status, headers, body = request("/example.backup.txt")
            assert status == 200 and headers["Content-Type"] == "text/plain"
            assert body == b"last extension"
            assert request("/" + filename)[2] == b"long extension"
            status, headers, body = request("/list/")
            assert status == 200 and len(body) == int(headers["Content-Length"])
            assert b"report-000.txt" in body and b"report-079.txt" in body
            assert b"notes &amp; references.txt" in body
            assert b'href="/list/folder/"' in body
            assert body.index(b"folder/") < body.index(b"report-")
            assert request("/list")[2] == body
            status, headers, blank = request("/list/", "HEAD")
            assert status == 200 and not blank and int(headers["Content-Length"]) == len(body)
            print("PASS:", "TLS" if args.tls else "HTTP",
                  "files, MIME selection, virtual hosts, complete directory and HEAD")
        finally:
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGTERM)
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    os.killpg(proc.pid, signal.SIGKILL)
                    proc.wait()
            log.seek(0)
            output = log.read()
            if "AddressSanitizer" in output or "runtime error:" in output:
                raise RuntimeError("Instrumented server reported a memory or UB diagnostic:\n" + output)
