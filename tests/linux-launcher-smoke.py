"""Verify Linux launcher mode selection and lifecycle with a disposable site."""
import http.client
import os
from pathlib import Path
import shutil
import socket
import ssl
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BODY = b"Cornelia launcher smoke\n"


def reserve_ports():
    with socket.socket() as a, socket.socket() as b:
        a.bind(("127.0.0.1", 0))
        b.bind(("127.0.0.1", 0))
        return a.getsockname()[1], b.getsockname()[1]


with tempfile.TemporaryDirectory(prefix="cornelia-launcher-") as directory:
    home = Path(directory)
    for folder in ("bin", "conf", "log", "www", "cert"):
        (home / folder).mkdir()
    for name in ("cornelia.sh", "cornelia_d", "cornelia_tls"):
        shutil.copy2(ROOT / "bin" / name, home / "bin" / name)
    for name in ("401.txt", "403.txt", "404.txt", "500.txt", "Access-Control-Allow.txt"):
        shutil.copyfile(ROOT / "conf" / name, home / "conf" / name)
    (home / "www/index.html").write_bytes(BODY)
    cert, key = home / "cert/cert.pem", home / "cert/key.pem"
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                    "-nodes", "-days", "1", "-subj", "/CN=localhost",
                    "-addext", "subjectAltName=DNS:localhost",
                    "-keyout", str(key), "-out", str(cert)],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    http_port, tls_port = reserve_ports()
    (home / "conf/corny.conf").write_text(f"""[server_conf]
server.name=LauncherSmoke
server.bind.address=127.0.0.1
server.port={http_port}
server.tls.port={tls_port}
server.www_root=www
server.default_page=index.html
server.cgi-bin=/../cgi-bin/
server.allow_dir_listning=no
server.allow.http.put=no
server.allow.http.delete=no
server.max_post_data=2097152
server.max.keep_alive.requests=10
server.keep_alive.timeout=500000
server.tls.certcrt={cert}
server.tls.keycrt={key}
[server_conf]
[content_type_conf]
.html=text/html
[content_type_conf]
""")
    env = dict(os.environ, CORNELIA_HOME=directory,
               LD_LIBRARY_PATH=f"{ROOT}/openssl:{ROOT}/libz:" + os.environ.get("LD_LIBRARY_PATH", ""))
    env.pop("CORNELIA_HTTP_USE_TLS", None)

    def launch(action, mode, http_tls=False):
        actual = dict(env)
        if http_tls:
            actual["CORNELIA_HTTP_USE_TLS"] = "1"
        return subprocess.check_output([str(home / "bin/cornelia.sh"), action, mode],
                                       cwd=home, env=actual, text=True, timeout=20)

    def assert_binary(mode, name):
        pid = int((home / "run" / f"cornelia-{mode}.pid").read_text())
        assert Path(f"/proc/{pid}/exe").resolve() == home / "bin" / name
        assert "RUNNING" in launch("status", mode)

    def request(tls=False):
        conn = (http.client.HTTPSConnection("localhost", tls_port, timeout=5,
                                            context=ssl.create_default_context(cafile=str(cert)))
                if tls else http.client.HTTPConnection("127.0.0.1", http_port, timeout=5))
        try:
            conn.request("GET", "/", headers={"Connection": "close"})
            response = conn.getresponse()
            assert response.status == 200 and response.read() == BODY
        finally:
            conn.close()

    try:
        launch("start", "http")
        assert_binary("http", "cornelia_d")
        request()
        launch("start", "tls")
        assert_binary("tls", "cornelia_tls")
        request(tls=True)
        launch("restart", "http", http_tls=True)
        assert_binary("http", "cornelia_tls")
        request()
        launch("stop", "http")
        assert "STOPPED" in launch("status", "http")
        request(tls=True)
        launch("stop", "tls")
        assert "STOPPED" in launch("status", "tls")
    finally:
        launch("stop", "http")
        launch("stop", "tls")
print("PASS: launcher HTTP/TLS binary selection, restart, status and independent shutdown")
