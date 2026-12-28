#!/usr/bin/env python3
"""Run on Windows from a built checkout:
    py -3 tests/windows-directory-smoke.py
    py -3 tests/windows-directory-smoke.py --tls

Starts isolated loopback servers with listing disabled/enabled.
Does not modify the real configuration or document root.
"""
import argparse
import base64
import ctypes
import http.client
import os
from pathlib import Path
import signal
import socket
import ssl
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tls", action="store_true")
    args = parser.parse_args()
    if os.name != "nt":
        parser.error("Run this smoke test on Windows.")
    exe = ROOT / "bin" / ("cornelia_tls.exe" if args.tls else "cornelia_d.exe")
    mkpasswd = ROOT / "bin/mkpasswd.exe"
    if not exe.is_file() or not mkpasswd.is_file():
        parser.error("Build Cornelia and mkpasswd.exe first.")
    password = b"cornelia-dir-test-2026!"
    auth = "Basic " + base64.b64encode(b"alice:" + password).decode("ascii")

    with tempfile.TemporaryDirectory(prefix="CorneliaDirectory-") as directory:
        home = Path(directory)
        for folder in ("conf", "log", "cert", "cgi-bin", "www", "www/tree",
                       "www/tree/child", "www/tree/private", "www/admin",
                       "www/uploads", "www/cgi-bin", "www/with-index",
                       "www/empty", "outside"):
            (home / folder).mkdir()
        for path, content in (
            ("www/tree/readme.txt", b"ordinary file"),
            ("www/tree/private/secret.txt", b"private file"),
            ("www/admin/secret.txt", b"admin file"),
            ("www/tree/secret.passwd", b"not for HTTP"),
            ("www/tree/hidden.txt", b"hidden file"),
            ("www/tree/name with spaces.txt", b"unreachable URL"),
            ("www/tree/test.jspz", b"mapped script"),
            ("www/tree/run.exe", b"not executable"),
            ("www/with-index/index.html", b"index takes precedence"),
            ("www/with-index/other.txt", b"not a listing"),
            ("outside/outside.txt", b"outside root"),
        ):
            (home / path).write_bytes(content)
        hidden = home / "www/tree/hidden.txt"
        set_attributes = ctypes.windll.kernel32.SetFileAttributesW
        set_attributes.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32]
        set_attributes.restype = ctypes.c_int
        assert set_attributes(str(hidden), 2), "Could not set hidden attribute"
        hardlink = home / "www/tree/hard.txt"
        try:
            os.link(home / "outside/outside.txt", hardlink)
        except OSError as exc:
            print("Hard-link check skipped:", exc)
            hardlink = None

        # A directory junction normally needs no Developer Mode privilege.
        junction = home / "www/tree/junction"
        result = subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J",
                                 str(junction), str(home / "outside")],
                                capture_output=True)
        if result.returncode:
            print("Junction check skipped: mklink /J failed.")
            junction = None
        symlink = home / "www/tree/link.txt"
        try:
            symlink.symlink_to(home / "outside/outside.txt")
        except OSError as exc:
            print("Symlink check skipped:", exc)
            symlink = None

        try:
            credentials = subprocess.check_output(
                [str(mkpasswd), "--stdin", "alice"],
                input=password + b"\n" + password + b"\n")
            (home / "conf/admin.passwd").write_bytes(credentials)
            context = None
            if args.tls:
                subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                                "-nodes", "-days", "1", "-subj", "/CN=localhost",
                                "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
                                "-keyout", str(home / "cert/key.pem"),
                                "-out", str(home / "cert/cert.pem")],
                               check=True, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL)
                context = ssl.create_default_context(cafile=str(home / "cert/cert.pem"))

            config = home / "conf/corny-windows.conf"
            for enabled in (False, True):
                config.write_text(
                    "[server_conf]\nserver.name=CorneliaDirectoryTest\n"
                    "server.bind.address=127.0.0.1\nserver.port=8080\nserver.tls.port=8443\n"
                    "server.www_root=www\nserver.default_page=index.html\n"
                    f"server.allow_dir_listning={'yes' if enabled else 'no'}\n"
                    "server.cgi-bin=cgi-bin\nserver.allow.http.put=no\n"
                    "server.allow.http.delete=no\nserver.max.keep_alive.requests=100\n"
                    "server.keep_alive.timeout=2000000\nserver.max_post_data=2097152\n"
                    "server.tls.certcrt=cert/cert.pem\nserver.tls.keycrt=cert/key.pem\n"
                    "[server_conf]\n[auth_conf]\nauth.realms=admin,private\n"
                    "auth.admin.path=/admin\nauth.admin.users=admin.passwd\n"
                    "auth.private.path=/tree/private\nauth.private.users=admin.passwd\n"
                    "[auth_conf]\n[cgi_exec_conf]\n.cgi=[native]\n.exe=[native]\n"
                    ".jspz=[jspz]\n[cgi_exec_conf]\n",
                    encoding="ascii",
                )
                with socket.socket() as sock:
                    sock.bind(("127.0.0.1", 0))
                    port = sock.getsockname()[1]
                command = [str(exe), "-tls" if args.tls else "-http",
                           "-tls_p" if args.tls else "-p", str(port),
                           "-c", str(config)]
                proc = subprocess.Popen(
                    command, cwd=home, env=dict(os.environ, CORNELIA_HOME=str(home)),
                    creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)

                def connection():
                    if args.tls:
                        return http.client.HTTPSConnection("127.0.0.1", port,
                                                           timeout=10, context=context)
                    return http.client.HTTPConnection("127.0.0.1", port, timeout=10)

                def check(path, status, method="GET", authorized=False):
                    con = connection()
                    try:
                        headers = {"Authorization": auth} if authorized else {}
                        con.request(method, path, headers=headers)
                        response = con.getresponse()
                        data = response.read()
                        assert response.status == status, (method, path, status,
                                                           response.status, data[:500])
                        return data, response.getheaders()
                    finally:
                        con.close()

                try:
                    for _ in range(100):
                        if proc.poll() is not None:
                            raise RuntimeError(f"server exited: {proc.returncode}")
                        try:
                            assert check("/with-index/", 200)[0] == b"index takes precedence"
                            break
                        except OSError:
                            time.sleep(.1)
                    else:
                        raise TimeoutError("server did not start")

                    # Index, files, missing paths, method checks and auth work
                    # regardless of the listing flag.
                    assert check("/with-index", 200)[0] == b"index takes precedence"
                    assert check("/tree/readme.txt", 200)[0] == b"ordinary file"
                    check("/missing/", 404)
                    check("/tree/readme.txt/", 404)
                    check("/tree/../outside.txt", 400)
                    check("/tree/%2e%2e/outside.txt", 400)
                    check("/tree/", 405, method="POST")
                    check("/tree/", 204, method="OPTIONS")
                    check("/admin/", 401)
                    check("/tree/private/", 401)
                    check("/tree/secret.passwd", 403)

                    if not enabled:
                        for path in ("/", "/tree", "/tree/", "/empty/"):
                            check(path, 403)
                        check("/admin/", 403, authorized=True)
                    else:
                        root, _ = check("/", 200)
                        assert b'href="/tree/"' in root
                        assert b"back.gif" not in root
                        for prefix in (b'/admin/', b'/uploads/', b'/cgi-bin/'):
                            assert prefix not in root, root

                        page, headers = check("/tree/", 200)
                        assert check("/tree", 200)[0] == page
                        for marker in (b'href="/"', b'/res/back.gif',
                                       b'href="/tree/child/"', b'/res/folder.gif',
                                       b'href="/tree/readme.txt"', b'/res/text.gif',
                                       b'href="/tree/test.jspz"', b'/res/unknown.gif'):
                            assert marker in page, (marker, page)
                        assert page.index(b'child/') < page.index(b'readme.txt')
                        for name in (b'private/', b'secret.passwd', b'hidden.txt',
                                     b'name with spaces.txt', b'run.exe', b'hard.txt',
                                     b'junction/', b'link.txt', b'outside.txt'):
                            assert name not in page, (name, page)
                        assert int(dict(headers)["Content-Length"]) == len(page)

                        payload, headers = check("/tree/", 200, method="HEAD")
                        assert not payload
                        assert int(dict(headers)["Content-Length"]) == len(page)
                        assert b'Index of /empty/' in check("/empty/", 200)[0]
                        protected, headers = check("/admin/", 200, authorized=True)
                        assert b'href="/admin/secret.txt"' in protected
                        assert "private, no-store" in dict(headers)["Cache-Control"]
                        private, _ = check("/tree/private/", 200, authorized=True)
                        assert b'href="/tree/private/secret.txt"' in private

                        if hardlink:
                            check("/tree/hard.txt", 403)
                        if junction:
                            check("/tree/junction/", 403)
                        if symlink:
                            check("/tree/link.txt", 403)

                        # Static and listing responses can share a connection.
                        con = connection()
                        try:
                            con.request("GET", "/tree/")
                            resp = con.getresponse()
                            assert resp.status == 200 and resp.read() == page
                            sock = con.sock
                            con.request("GET", "/tree/readme.txt")
                            resp = con.getresponse()
                            assert resp.status == 200 and resp.read() == b"ordinary file"
                            assert con.sock is sock and sock is not None
                        finally:
                            con.close()

                    print(f"PASS: directory listing {'enabled' if enabled else 'disabled'}")
                finally:
                    if proc.poll() is None:
                        try:
                            proc.send_signal(signal.CTRL_BREAK_EVENT)
                            proc.wait(timeout=10)
                        except (OSError, subprocess.TimeoutExpired):
                            proc.terminate()
                            proc.wait(timeout=10)
                            raise RuntimeError("Console shutdown failed")
                        assert proc.returncode == 0, proc.returncode
        finally:
            if junction is not None:
                os.rmdir(junction)  # unlink junction, never recurse into it
            if symlink is not None:
                symlink.unlink()
            set_attributes(str(hidden), 0x80)
    print("PASS: Windows directory listing, icons, GET/HEAD, index precedence, auth and path protections")


if __name__ == "__main__":
    main()
