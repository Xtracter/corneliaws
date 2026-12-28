"""Cross-platform authentication integration test. Windows: py -3 tests/auth-smoke.py [--tls]
Linux: python3 tests/auth-smoke.py [--tls]. Uses only temporary credentials and site.
Build: make all cgi-test
"""
import argparse
import base64
import hashlib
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
windows = os.name == "nt"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--tls", action="store_true")
args = parser.parse_args()
password = b"Fixture password: not real!"
env = dict(os.environ)
if not windows:
    env["LD_LIBRARY_PATH"] = str(root / "openssl") + ":" + str(root / "libz") + ":" + env.get("LD_LIBRARY_PATH", "")
mkpasswd = root / "bin" / ("mkpasswd.exe" if windows else "mkpasswd")
exe = root / "bin" / (("cornelia_tls" if args.tls else "cornelia_d") + (".exe" if windows else ""))
fixture = root / "tests/cgi-fixture.cgi"
def record():
    data = subprocess.check_output([str(mkpasswd), "--stdin", "alice"],
                                   input=password+b"\n"+password+b"\n", env=env)
    user, digest = data.strip().split(b":")
    algorithm, iterations, salt, hashed = digest.split(b"$")
    assert user == b"alice" and algorithm == b"pbkdf2-sha256" and iterations == b"600000"
    expected = hashlib.pbkdf2_hmac("sha256", password, bytes.fromhex(salt.decode()), 600000)
    assert expected.hex().encode() == hashed
    return data
entry, entry2 = record(), record()
assert entry != entry2, "Random salt must differ"
bad = subprocess.run([str(mkpasswd), "--stdin", "alice"],
                     input=b"short\nshort\n", env=env, capture_output=True)
assert bad.returncode != 0 and not bad.stdout
print("PASS: mkpasswd, independent PBKDF2 vector, random salt, short password rejected")

def auth(user=b"alice", pw=password):
    return "Basic " + base64.b64encode(user+b":"+pw).decode()

with tempfile.TemporaryDirectory(prefix="CorneliaAuth-") as directory, \
     tempfile.TemporaryDirectory(prefix="CorneliaAuthOutside-") as outside_directory:
    home = Path(directory)
    outside = Path(outside_directory)
    (outside/"nested.passwd").write_bytes(entry2)
    for folder in ("conf", "log", "www", "www/admin", "www/admin/nested", "www/administer",
                   "www/private", "cgi-bin", "cert", "security", "security/team"):
        (home / folder).mkdir()
    for path in ("www/index.html", "www/admin/index.html", "www/admin/nested/index.html",
                 "www/administer/index.html", "www/private/index.html"):
        (home / path).write_bytes(b"fixture")
    shutil.copyfile(fixture, home / "cgi-bin/protected.cgi")
    if not windows:
        (home / "cgi-bin/protected.cgi").chmod(0o755)
        for name in ("401.txt", "403.txt", "404.txt", "500.txt", "Access-Control-Allow.txt"):
            shutil.copyfile(root/"conf"/name, home/"conf"/name)
    config = home/"conf"/("corny-windows.conf" if windows else "corny.conf")
    config.write_text(
        "[server_conf]\nserver.name=CorneliaAuthTest\nserver.www_root=www\n"
        "server.default_page=index.html\nserver.allow_dir_listning=no\n"
        "server.allow.http.put=no\nserver.allow.http.delete=no\n"
        "server.max.keep_alive.requests=100\nserver.keep_alive.timeout=2000000\n"
        "server.max_post_data=2097152\nserver.port=8080\nserver.tls.port=8443\n"
        "server.tls.certcrt=cert/test-cert.pem\nserver.tls.keycrt=cert/test-key.pem\n"
        "server.cgi-bin="+("cgi-bin" if windows else "/../cgi-bin/")+"\n[server_conf]\n"
        "[auth_conf]\nauth.realms=admin,nested,cgi,private\n"
        "auth.admin.path=/admin\nauth.admin.users=admin.passwd\n"
        "auth.nested.path=/admin/nested\nauth.nested.users=security\\team/nested.passwd\n"
        "auth.cgi.path=/cgi-bin/protected.cgi\nauth.cgi.users=conf/admin.passwd\n"
        "auth.private.path=/private\nauth.private.users=./root.passwd\n[auth_conf]\n"
        "[cgi_exec_conf]\n.cgi="+("[native]" if windows else "[shell]")+"\n[cgi_exec_conf]\n"
        "[content_type_conf]\n.html=text/html\n[content_type_conf]\n"
    )
    credentials = home/"conf/admin.passwd"
    credentials.write_bytes(entry)
    # Legacy basename looks only in conf, not in the home root.
    (home/"admin.passwd").write_bytes(entry)
    (home/"root.passwd").write_bytes(entry)
    nested_dir = home/"security/team"
    nested_credentials = nested_dir/"nested.passwd"
    nested_credentials.write_bytes(entry2)
    try:
        os.symlink(home/"www/admin/index.html", home/"www/alias.html")
        alias = True
    except OSError:
        alias = False
        print("Symlink test skipped (no permission).")
    os.link(home/"www/private/index.html", home/"www/hardlink.html")
    if args.tls:
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
                        "-keyout", str(home/"cert/test-key.pem"), "-out", str(home/"cert/test-cert.pem")],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        context = ssl.create_default_context(cafile=str(home/"cert/test-cert.pem"))
    with socket.socket() as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    command = [str(exe), "-tls" if args.tls else "-http",
               ("-tls_p" if windows else "-tsl_p") if args.tls else "-p", str(port),
               "-c", str(config)]
    # Windows launcher accepts -c; Linux parser uses workdir-relative files.
    popen = dict(creationflags=subprocess.CREATE_NEW_PROCESS_GROUP) if windows else dict(start_new_session=True)
    proc = subprocess.Popen(command, cwd=home, env=dict(env, CORNELIA_HOME=str(home)), **popen)
    def connection():
        if args.tls:
            return http.client.HTTPSConnection("127.0.0.1", port, context=context, timeout=15)
        return http.client.HTTPConnection("127.0.0.1", port, timeout=15)
    def check(path, status, header=None, method="GET", body=None, realm=None):
        con = connection()
        try:
            headers = {"Connection": "close"}
            if header is not None: headers["Authorization"] = header
            con.request(method, path, headers=headers, body=body)
            res = con.getresponse()
            data = res.read()
            assert res.status == status, (path, status, res.status, data[:100])
            if realm:
                assert res.getheader("WWW-Authenticate") == 'Basic realm="'+realm+'"'
            if method == "HEAD" or status == 401: assert not data
            return data, res.getheaders()
        finally:
            con.close()
    try:
        for i in range(100):
            if proc.poll() is not None: raise RuntimeError(f"server exited {proc.returncode}")
            # Probe with a real request and TLS handshake when applicable.
            # A bare TCP connection to the TLS listener causes a spurious EOF.
            try:
                check("/", 200)
                break
            except OSError:
                time.sleep(.1)
        else: raise RuntimeError("server never listened")
        check("/", 200)
        check("/administer/", 200)
        for target in ("/admin", "/admin/", "/admin/index.html"):
            check(target, 401, realm="admin")
            assert check(target, 200, auth())[0] == b"fixture"
        check("/admin/index.html", 401, auth(pw=b"wrong password 12345"), realm="admin")
        check("/admin/index.html", 401, auth(user=b"nobody"), realm="admin")
        check("/admin/index.html", 401, "Basic !!!=", realm="admin")
        check("/admin/index.html", 401, "Bearer nonsense", realm="admin")
        check("/admin/index.html", 401, method="HEAD", realm="admin")
        check("/admin/index.html", 200, auth(), method="HEAD")
        check("/admin/nested/", 401, realm="nested")
        check("/admin/nested/", 200, auth())
        check("/private/", 401, realm="private")
        if windows:
            check("/rest/", 403)  # Built-in reserved root without configured realm
            check("/ADMIN/index.html", 401, realm="admin")
            check("/ADMIN/index.html", 200, auth())
        if alias: check("/alias.html", 403)
        check("/hardlink.html", 403)
        (home/"www/hardlink.html").unlink()
        check("/private/", 200, auth())
        # A rejected target must return its complete, framed response even
        # on Windows TCP, rather than resetting with unread header bytes.
        data, headers = check("/admin/../index.html", 400)
        assert data and int(dict(headers)["Content-Length"]) == len(data)
        assert dict(headers)["Connection"].lower() == "close"
        check("/%2e%2e/index.html", 400)
        check("/admin/../index.html", 400, method="HEAD")
        # Reject the same way after an earlier authenticated keep-alive request.
        con = connection()
        con.request("GET", "/admin/index.html", headers={"Authorization": auth()})
        res = con.getresponse()
        assert res.status == 200 and res.read() == b"fixture"
        con.request("GET", "/admin/../index.html", headers={"X-Test": "header still pending"})
        res = con.getresponse()
        assert res.status == 400 and res.read()
        assert res.getheader("Connection").lower() == "close"
        con.close()
        print("PASS: malformed target responses are complete and close cleanly")
        # Reused connection: do not inherit an earlier request's authentication.
        con = connection()
        con.request("GET", "/admin/index.html", headers={"Authorization": auth()})
        res = con.getresponse()
        assert res.status == 200 and res.read() == b"fixture"
        assert "no-store" in res.getheader("Cache-Control", "")
        con.request("GET", "/admin/index.html")
        res = con.getresponse()
        assert res.status == 401 and res.read() == b""
        con.close()
        # Duplicate Authorization headers must fail, even if both are correct.
        con = connection()
        con.putrequest("GET", "/admin/index.html")
        con.putheader("Authorization", auth())
        con.putheader("Authorization", auth())
        con.endheaders()
        res = con.getresponse()
        assert res.status == 401 and res.read() == b""
        con.close()
        check("/cgi-bin/protected.cgi", 401, realm="cgi")
        if windows:
            con = connection()
            con.putrequest("POST", "/cgi-bin/protected.cgi?echo")
            con.putheader("Content-Length", "4")
            con.putheader("Expect", "100-continue")
            con.endheaders()
            res = con.getresponse()
            assert res.status == 401 and res.read() == b""
            con.close()
        data, _ = check("/cgi-bin/protected.cgi?env", 200, auth())
        values = dict(line.split(b"=", 1) for line in data.splitlines())
        assert values[b"REMOTE_USER"] == b"alice" and values[b"AUTH_TYPE"] == b"Basic"
        assert values[b"HTTP_AUTHORIZATION"] == b""
        assert check("/cgi-bin/protected.cgi?echo", 200, auth(), method="POST", body=b"binary\x00")[0] == b"binary\x00"
        # Fail closed on missing, legacy, malformed and duplicate records.
        credentials.unlink()
        check("/admin/", 401, auth(), realm="admin")
        for invalid in (b"alice:legacy-des-value\n", entry+b"bad\n", entry+entry):
            credentials.write_bytes(invalid)
            check("/admin/", 401, auth(), realm="admin")
        credentials.write_bytes(entry)
        check("/admin/", 200, auth())

        # An outside file containing valid credentials must never authenticate.
        # Test both a file link and an intermediate directory link.
        nested_credentials.unlink()
        try:
            os.symlink(outside/"nested.passwd", nested_credentials)
        except OSError:
            if not windows: raise
            print("Password file symlink test skipped (no permission).")
        else:
            check("/admin/nested/", 401, auth(), realm="nested")
            nested_credentials.unlink()
        os.link(outside/"nested.passwd", nested_credentials)
        check("/admin/nested/", 401, auth(), realm="nested")
        nested_credentials.unlink()
        if not windows:
            os.mkfifo(nested_credentials)
            check("/admin/nested/", 401, auth(), realm="nested")
            nested_credentials.unlink()
        nested_credentials.mkdir()
        check("/admin/nested/", 401, auth(), realm="nested")
        nested_credentials.rmdir()
        nested_dir.rmdir()
        if windows:
            # Junctions do not need Windows Developer Mode. Do not silently skip.
            subprocess.run(["cmd.exe", "/d", "/c", "mklink", "/J",
                            str(nested_dir), str(outside)], check=True,
                           stdout=subprocess.DEVNULL)
            try:
                check("/admin/nested/", 401, auth(), realm="nested")
            finally:
                os.rmdir(nested_dir)  # Remove only the junction.
        else:
            os.symlink(outside, nested_dir, target_is_directory=True)
            try:
                check("/admin/nested/", 401, auth(), realm="nested")
            finally:
                nested_dir.unlink()
        nested_dir.mkdir()
        nested_credentials.write_bytes(entry2)
        check("/admin/nested/", 200, auth())
        print("PASS: explicit relative paths, legacy conf lookup, root path, linked/nonregular files rejected")
        print("PASS: auth challenges, valid/invalid credentials, path boundaries, aliases,"
              " realm isolation, keep-alive, duplicate headers, missing/legacy/malformed files")
    finally:
        if proc.poll() is None:
            proc.send_signal(signal.CTRL_BREAK_EVENT if windows else signal.SIGTERM)
            try: proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
                raise

    # Configuration errors must fail at startup, rather than silently dropping
    # a realm or binding to a different file.
    original = config.read_text()
    for unsafe in ("../admin.passwd", r"..\admin.passwd", "conf/../admin.passwd",
                   r"conf\..\admin.passwd", "/admin.passwd", r"\admin.passwd",
                   r"C:\admin.passwd", "C:admin.passwd", r"\\host\share\admin.passwd",
                   "conf//admin.passwd", "conf/./admin.passwd", "conf./admin.passwd",
                   "conf/NUL.passwd", "conf/COM1/admin.passwd", "conf/admin.txt",
                   "conf/admin.passwd:stream", "conf/.passwd", "conf/a b.passwd",
                   "a"*121+".passwd"):
        config.write_text(original.replace("auth.admin.users=admin.passwd",
                                           "auth.admin.users="+unsafe))
        run = subprocess.run(command, cwd=home, env=dict(env, CORNELIA_HOME=str(home)),
                             capture_output=True, timeout=15)
        assert run.returncode != 0 and b"Invalid authentication configuration" in run.stderr, (
            unsafe, run.returncode, run.stderr)
    config.write_text(original)
    print("PASS: unsafe password paths rejected at configuration time")
