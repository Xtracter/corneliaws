"""Preview 4 native Windows integration: py -3 tests/windows-upload-smoke.py

Runs both TLS and plaintext HTTP using temporary files, accounts and certs.
Requires Python 3, OpenSSL CLI and the native Windows Preview 4 executables.
"""
import base64
import concurrent.futures
import contextlib
import http.client
import os
from pathlib import Path
import signal
import socket
import ssl
import subprocess
import tempfile
import time

if os.name != "nt":
    raise SystemExit("Run in a real Windows console; this test targets NTFS and Win32.")
ROOT = Path(__file__).resolve().parents[1]
SECRET = b"Preview4 test password only!"
AUTH = "Basic " + base64.b64encode(b"uploader:" + SECRET).decode()
WRITE = {"Authorization": AUTH, "X-Cornelia-Write": "1"}
READ = {"Authorization": AUTH}
DATA = bytes(range(256))*257 + b"\x00\r\n\xff"

def free_port():
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        return sock.getsockname()[1]

with tempfile.TemporaryDirectory(prefix="CorneliaUpload-") as directory:
    home = Path(directory)
    for folder in ("conf", "log", "www", "www/uploads", "cgi-bin", "uploads", "cert"):
        (home/folder).mkdir()
    store = home/"uploads"
    (home/"www/index.html").write_bytes(b"STATIC")
    (home/"www/uploads/public.txt").write_bytes(b"not the isolated store")
    (home/"outside.txt").write_bytes(b"DO NOT CHANGE")
    (home/"www/admin.txt").write_bytes(b"STATIC ADMIN")
    (store/"existing.txt").write_bytes(b"old")
    (store/"folder.bin").mkdir()
    os.link(home/"outside.txt", store/"hardlink.bin")
    try:
        os.symlink(home/"outside.txt", store/"symlink.bin")
        symlink = True
    except OSError:
        symlink = False
        print("Symlink test skipped (no permission).")

    entry = subprocess.check_output([str(ROOT/"bin/mkpasswd.exe"), "--stdin", "uploader"],
                                    input=SECRET+b"\n"+SECRET+b"\n")
    (home/"conf/uploads.passwd").write_bytes(entry)
    subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                    "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
                    "-keyout", str(home/"cert/windows-key.pem"),
                    "-out", str(home/"cert/windows-cert.pem")],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    context = ssl.create_default_context(cafile=str(home/"cert/windows-cert.pem"))
    source = (ROOT/"conf/corny-windows.conf").read_text()
    assert "auth.uploads.path=/uploads" in source, "Preview 4 config is required"
    config = home/"conf/corny-windows.conf"
    disabled = source
    enabled = source.replace("server.allow.http.put=no", "server.allow.http.put=yes").replace(
        "server.allow.http.delete=no", "server.allow.http.delete=yes")
    # Default cap differs from the max allowed by the build. Use a smaller
    # configured limit so a real oversized-body test is cheap.
    enabled = enabled.replace("server.max_post_data=2097152", "server.max_post_data=131072")
    env = dict(os.environ, CORNELIA_HOME=str(home))
    def cmd(tls, port):
        return [str(ROOT/"bin"/("cornelia_tls.exe" if tls else "cornelia_d.exe")),
                "-tls" if tls else "-http", "-tls_p" if tls else "-p", str(port),
                "-c", str(config)]

    def stop(proc):
        if proc.poll() is None:
            proc.send_signal(signal.CTRL_BREAK_EVENT)
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.terminate()
                proc.wait(timeout=5)
                raise AssertionError("Listener failed console shutdown")
        assert proc.returncode == 0, proc.returncode

    @contextlib.contextmanager
    def server(tls, text):
        config.write_text(text)
        port = free_port()
        proc = subprocess.Popen(cmd(tls, port), cwd=home, env=env,
                                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
        def connection():
            if tls:
                return http.client.HTTPSConnection("127.0.0.1", port, timeout=15, context=context)
            return http.client.HTTPConnection("127.0.0.1", port, timeout=15)
        def show_errors():
            logfile = home/"log/error.log"
            if logfile.exists():
                print("Temporary server error log:")
                print(logfile.read_text(errors="replace")[-4000:])
        def check(method, path, status, headers=None, body=None, expected=None):
            con = connection()
            try:
                con.request(method, path, headers={"Connection": "close", **(headers or {})}, body=body)
                res = con.getresponse()
                data = res.read()
                if res.status != status:
                    show_errors()
                assert res.status == status, (method, path, status, res.status, data[:200])
                if expected is not None:
                    assert data == expected, (method, path, len(data))
                return res.getheaders(), data
            finally:
                con.close()

        # Send only headers for any request expected to be rejected before
        # body acceptance. A 100 response here would hang until timeout and
        # correctly fail the test, instead of silently sending the body.
        def reject_put(path, status, headers=None, length=4, expect=True):
            con = connection()
            try:
                con.putrequest("PUT", path)
                for k, v in (headers or {}).items():
                    con.putheader(k, v)
                if length is not None:
                    con.putheader("Content-Length", str(length))
                if expect:
                    con.putheader("Expect", "100-continue")
                con.putheader("Connection", "close")
                con.endheaders()
                res = con.getresponse()
                data = res.read()
                if res.status != status:
                    show_errors()
                assert res.status == status, (path, status, res.status, data)
                return dict(res.getheaders())
            finally:
                con.close()

        def expect_put(name, payload, truncate=False):
            # Real Expect exchange to test successful interim response and
            # concurrent creation without sending bodies to rejected requests.
            raw = socket.create_connection(("127.0.0.1", port), timeout=15)
            sock = context.wrap_socket(raw, server_hostname="127.0.0.1") if tls else raw
            def response(stream):
                line = stream.readline()
                assert line.startswith(b"HTTP/"), line
                code = int(line.split()[1])
                headers = {}
                while True:
                    line = stream.readline()
                    assert line, "truncated headers"
                    if line == b"\r\n":
                        return code, headers
                    k, v = line.split(b":", 1)
                    headers[k.lower()] = v.strip()
            with sock, sock.makefile("rb") as stream:
                request = (f"PUT /uploads/{name} HTTP/1.1\r\nHost: localhost\r\n"
                           f"Authorization: {AUTH}\r\nX-Cornelia-Write: 1\r\n"
                           f"Content-Length: {len(payload)}\r\nExpect: 100-continue\r\n"
                           "Connection: close\r\n\r\n")
                sock.sendall(request.encode("ascii"))
                code, headers = response(stream)
                if code == 100:
                    if truncate:
                        sock.sendall(payload[:5])
                        return 100
                    sock.sendall(payload)
                    code, headers = response(stream)
                assert not int(headers.get(b"content-length", b"0")), headers
                if code >= 500:
                    show_errors()
                return code
        try:
            for _ in range(100):
                if proc.poll() is not None:
                    raise RuntimeError(f"server exited: {proc.returncode}")
                try:
                    check("GET", "/", 200, expected=b"STATIC")
                    break
                except OSError:
                    time.sleep(.1)
            else:
                raise TimeoutError("listener did not start")
            yield check, reject_put, expect_put
        finally:
            stop(proc)

    with server(False, enabled) as (check, reject, _):
        # Even enabled flags and valid credentials must not permit plaintext.
        headers, _ = check("GET", "/uploads/existing.txt", 403)
        assert not any(k.lower() == "www-authenticate" for k, _ in headers)
        reject("/uploads/no-http.bin", 403, WRITE)
        check("DELETE", "/uploads/existing.txt", 403, WRITE)
        check("GET", "/index.html", 200, expected=b"STATIC")
    assert not (store/"no-http.bin").exists() and (store/"existing.txt").read_bytes() == b"old"
    print("PASS: plaintext HTTP cannot access the store")

    with server(True, disabled) as (check, reject, _):
        check("GET", "/uploads/existing.txt", 200, READ, expected=b"old")
        reject("/uploads/disabled.bin", 405, WRITE)
        check("DELETE", "/uploads/existing.txt", 405, WRITE)
        headers, _ = check("OPTIONS", "/uploads", 204, READ)
        assert "PUT" not in dict(headers)["Allow"] and "DELETE" not in dict(headers)["Allow"]
    assert not (store/"disabled.bin").exists()
    with server(True, enabled.replace("server.allow.http.delete=yes", "server.allow.http.delete=no")) as (check, reject, _):
        check("PUT", "/uploads/put-only.bin", 201, WRITE, b"x", b"")
        check("DELETE", "/uploads/put-only.bin", 405, WRITE)
    with server(True, enabled.replace("server.allow.http.put=yes", "server.allow.http.put=no")) as (check, reject, _):
        reject("/uploads/no-put.bin", 405, WRITE)
        check("DELETE", "/uploads/put-only.bin", 204, WRITE)
    print("PASS: PUT and DELETE disabled independently by configuration")

    with server(True, enabled) as (check, reject, expect_put):
        headers, _ = check("GET", "/uploads/existing.txt", 401)
        assert dict(headers)["WWW-Authenticate"] == 'Basic realm="uploads"'
        reject("/uploads/no-auth.bin", 401, {"X-Cornelia-Write": "1"})
        reject("/uploads/bad-auth.bin", 401, {"Authorization": "Basic invalid", "X-Cornelia-Write": "1"})
        reject("/uploads/no-intent.bin", 403, READ)
        reject("/uploads/origin.bin", 403, {**WRITE, "Origin": "https://example.test"})
        check("DELETE", "/uploads/existing.txt", 401, {"X-Cornelia-Write": "1"})
        check("DELETE", "/uploads/existing.txt", 403, READ)
        check("DELETE", "/uploads/existing.txt", 403, {**WRITE, "Origin": "https://example.test"})
        assert (store/"existing.txt").read_bytes() == b"old"
        assert not any((store/name).exists() for name in
            ("no-auth.bin", "bad-auth.bin", "no-intent.bin", "origin.bin"))

        headers, _ = check("OPTIONS", "/uploads/", 204, READ)
        assert "PUT" in dict(headers)["Allow"] and "DELETE" in dict(headers)["Allow"]
        headers, _ = check("PUT", "/uploads/new.bin", 201, WRITE, DATA, b"")
        assert dict(headers)["Location"] == "/uploads/new.bin"
        assert (store/"new.bin").read_bytes() == DATA
        headers, _ = check("GET", "/UPLOADS/new.bin", 200, READ, expected=DATA)
        assert dict(headers)["Content-Disposition"] == 'attachment; filename="new.bin"'
        assert dict(headers)["Content-Type"] == "application/octet-stream"
        assert "no-store" in dict(headers)["Cache-Control"]
        headers, _ = check("HEAD", "/uploads/new.bin", 200, READ, expected=b"")
        assert int(dict(headers)["Content-Length"]) == len(DATA)
        reject("/uploads/new.bin", 409, WRITE)
        reject("/uploads/new.bin", 412, {**WRITE, "If-None-Match": "*"})
        assert (store/"new.bin").read_bytes() == DATA
        check("PUT", "/uploads/empty.txt", 201, WRITE, b"", b"")
        check("GET", "/uploads/empty.txt", 200, READ, expected=b"")
        check("DELETE", "/uploads/empty.txt", 204, WRITE, expected=b"")
        check("DELETE", "/uploads/new.bin", 204, WRITE, expected=b"")
        check("DELETE", "/uploads/new.bin", 404, WRITE)
        assert not (store/"new.bin").exists()
        print("PASS: authenticated binary create, download, HEAD, collision, zero bytes and delete")

        reject("/uploads/large.bin", 413, WRITE, 131073)
        reject("/uploads/absent-length.bin", 411, WRITE, None, False)
        reject("/uploads/bad-range.bin", 400, {**WRITE, "Content-Range": "bytes 0-3/8"})
        reject("/uploads/bad-encoding.bin", 400, {**WRITE, "Content-Encoding": "gzip"})
        reject("/uploads/wrong-expect.bin", 417, WRITE, 0)
        reject("/uploads/duplicate.bin", 400, {**WRITE, "content-length": "4"})
        reject("/uploads/chunked.bin", 400, {**WRITE, "Transfer-Encoding": "chunked"}, None)
        assert not any((store/name).exists() for name in
            ("large.bin", "absent-length.bin", "bad-range.bin", "bad-encoding.bin",
             "wrong-expect.bin", "duplicate.bin", "chunked.bin"))

        # Only one regular file directly under the store is addressable.
        for path, status in (
            ("/index.html", 405), ("/cgi-bin/protected.cgi", 405),
            ("/uploads/../index.html", 400), ("/uploads/%2e%2e/index.html", 400),
            ("/uploads/sub/file.bin", 403), ("/uploads/evil.exe", 403),
            ("/uploads/evil.exe.txt", 403), ("/uploads/html.html", 403),
            ("/uploads/file.bin:ads", 400), ("/uploads/CON.txt", 400),
            ("/uploads/file.bin?x=1", 400), ("/uploads/.temp.bin", 400),
        ):
            reject(path, status, WRITE)
        for path in ("/uploads/hardlink.bin", "/uploads/folder.bin"):
            check("GET", path, 403, READ)
            check("DELETE", path, 403, WRITE)
        if symlink:
            check("GET", "/uploads/symlink.bin", 403, READ)
            check("DELETE", "/uploads/symlink.bin", 403, WRITE)
        check("GET", "/uploads/public.txt", 404, READ) # never use www/uploads
        check("GET", "/index.html", 200, expected=b"STATIC")
        assert (home/"outside.txt").read_bytes() == b"DO NOT CHANGE"
        print("PASS: framing, size limits, dangerous names, traversal, hardlinks and isolated roots")

        assert expect_put("expect.bin", DATA) == 201
        assert (store/"expect.bin").read_bytes() == DATA
        # Four independently authenticated workers racing for the same name.
        candidates = [b"candidate-" + bytes([i])*10000 for i in range(4)]
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            codes = list(pool.map(lambda p: expect_put("race.bin", p), candidates))
        assert codes.count(201) == 1 and codes.count(409) == 3, codes
        assert (store/"race.bin").read_bytes() == candidates[codes.index(201)]

        assert expect_put("truncated.bin", DATA, truncate=True) == 100
        time.sleep(.5)
        check("GET", "/uploads/truncated.bin", 404, READ)
        assert not (store/"truncated.bin").exists()
        assert not list(store.glob(".corny-upload-*.tmp"))
        print("PASS: Expect: 100-continue, truncated-body cleanup and concurrent create-only publication")

    def rejected_config(text):
        config.write_text(text)
        proc = subprocess.Popen(cmd(True, free_port()), cwd=home, env=env,
                                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            out, err = proc.communicate(timeout=5)
        except subprocess.TimeoutExpired:
            proc.terminate()
            proc.communicate(timeout=5)
            raise AssertionError("Unsafe configuration started a listener")
        assert proc.returncode != 0, (out, err)

    rejected_config(enabled.replace("auth.uploads.path=/uploads", "auth.uploads.path=/other"))
    rejected_config(enabled.replace("server.www_root=www", "server.www_root=uploads"))
    rejected_config(enabled.replace("server.cgi-bin=cgi-bin", "server.cgi-bin=uploads"))
    # An existing junction is a reparse point even when Windows symlink
    # creation requires extra permission. Remove only the junction itself.
    moved = home/"real-uploads"
    store.rename(moved)
    try:
        rejected_config(enabled)  # write enabled without a store
        result = subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J", str(store), str(moved)],
                                capture_output=True)
        if result.returncode == 0:
            try: rejected_config(enabled)
            finally: os.rmdir(store)
        else:
            print("Junction test skipped (mklink /J not permitted).")
    finally:
        moved.rename(store)
    print("PASS: fail-closed config without exact realm, with missing store, or overlapping www/CGI root")

    # A missing or malformed credential file must never allow creation.
    (home/"conf/uploads.passwd").unlink()
    with server(True, enabled) as (check, reject, _):
        reject("/uploads/missing-password.bin", 401, WRITE)
    (home/"conf/uploads.passwd").write_bytes(b"uploader:legacy\n")
    with server(True, enabled) as (check, reject, _):
        reject("/uploads/legacy-password.bin", 401, WRITE)
    assert not (store/"missing-password.bin").exists() and not (store/"legacy-password.bin").exists()
    print("PASS: missing/legacy password files fail closed")
    print("PASS: Windows Preview 4 upload and delete suite")
