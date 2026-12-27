"""JSPZ Java renderer test; native Windows CGI integration on Windows.

Windows: make -f makefile.windows http tls jspz
Run: py -3 tests/jspz-smoke.py [--tls]
Linux: python3 tests/jspz-smoke.py (Java renderer only, JDK 21).
Requires a JDK accessible via JAVA_HOME or PATH; TLS test needs openssl.
Uses disposable home, configuration, and certificate; no changes to real site.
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

ROOT = Path(__file__).resolve().parents[1]
WINDOWS = os.name == "nt"
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--tls", action="store_true")
args = parser.parse_args()
java_name = "java.exe" if WINDOWS else "java"
java_home = os.environ.get("JAVA_HOME")
java = Path(java_home, "bin", java_name) if java_home else None
if not java or not java.is_file():
    found = shutil.which(java_name)
    if not found:
        raise SystemExit("Install JDK 21 and set JAVA_HOME or PATH.")
    java = Path(found)
java = java.absolute()
PAGE = r'''<%@ page import="java.util.*" contentType="text/plain; charset=UTF-8" %><%!
String greeting() { return "hello"; }
%><%=greeting()%>|<%=request.getRequestMethod()%>|<%=request.getParameter("name")%>|<%
byte[] body = request.getPostData();
out.print(body == null ? 0 : body.length);
if (body != null) out.print("|" + HexFormat.of().formatHex(body));
%>|literal "quotes", \path, \u0041, ÅÄÖ, 🐎<%-- not output --%>'''
PAYLOAD = b"\x00\x01\xff\r\n"
TAIL = '|literal "quotes", \\path, \\u0041, ÅÄÖ, 🐎'.encode("utf-8")
EXPECTED = b"hello|POST|Alice|5|0001ff0d0a" + TAIL

with tempfile.TemporaryDirectory(prefix="Cornelia JSPZ ") as directory:
    home = Path(directory)
    for folder in ("conf", "log", "www", "cgi-bin", "jspz", "cert", "bin"):
        (home / folder).mkdir()
    shutil.copyfile(ROOT / "jspz/Jspz.java", home / "jspz/Jspz.java")
    page = home / "cgi-bin/test.jspz"
    page.write_text(PAGE, encoding="utf-8")
    (home / "cgi-bin/bad.jspz").write_text("<%= this is not Java %>", encoding="utf-8")
    (home / "www/test.jspz").write_text(PAGE, encoding="utf-8")
    (home / "www/index.html").write_bytes(b"STATIC")
    env = dict(os.environ, CORNELIA_HOME=str(home), REQUEST_METHOD="POST",
               QUERY_STRING="invalid&name=Alice", CONTENT_LENGTH=str(len(PAYLOAD)),
               CONTENT_TYPE="application/octet-stream")

    def standalone(command, child_env=env):
        result = subprocess.run(command, env=child_env, input=PAYLOAD, capture_output=True, timeout=30)
        assert result.returncode == 0, result.stderr.decode(errors="replace")
        header, body = result.stdout.split(b"\r\n\r\n", 1)
        assert header == b"Content-Type: text/plain; charset=UTF-8", header
        assert body == EXPECTED, (body, EXPECTED)

    standalone([str(java), str(home / "jspz/Jspz.java"), str(page)])
    bad = subprocess.run([str(java), str(home/"jspz/Jspz.java"), str(home/"cgi-bin/bad.jspz")],
                         env=env, capture_output=True, timeout=30)
    assert bad.returncode != 0 and not bad.stdout and b"compilation failed" in bad.stderr
    # Verify original template format with safe fixture environment; never display
    # the original demo's environment-variable dump on test output.
    original = ROOT / "www/test.jspz"
    if original.is_file():
        minimal = dict(CORNELIA_HOME=str(home), REQUEST_METHOD="GET",
                       QUERY_STRING="", CONTENT_LENGTH="0")
        if WINDOWS:
            for name in ("SystemRoot", "WINDIR", "TEMP", "TMP"):
                if name in os.environ:
                    minimal[name] = os.environ[name]
        r = subprocess.run([str(java), str(home/"jspz/Jspz.java"), str(original)],
                           env=minimal, capture_output=True, timeout=30)
        assert r.returncode == 0 and b"JSPZ awakening" in r.stdout
    print("PASS: Java JSPZ renderer, directives, globals, expressions, literal UTF-8, binary body, compile failure")
    if not WINDOWS:
        raise SystemExit(0)

    wrapper = ROOT / "bin/jspz.exe"
    assert wrapper.is_file(), "Build native jspz.exe first."
    # The shipped [jspz] mapping resolves the launcher relative to the
    # installation, even when the repository and server home differ.
    shutil.copyfile(wrapper, home / "bin/jspz.exe")
    wrapper = home / "bin/jspz.exe"
    launch = [str(wrapper), str(page)]
    override = home / "conf/jspz-java.path"
    discovery_env = dict(env)
    discovery_env.pop("CORNY_JSPZ_JAVA", None)
    discovery_env.pop("JAVA_HOME", None)
    # Keep system directories available, but remove other Java PATH entries.
    windows_dir = Path(os.environ["SystemRoot"])
    discovery_env["PATH"] = str(windows_dir / "System32") + os.pathsep + str(windows_dir)
    jdk_root = java.parent.parent
    if java.parent.name.lower() == "bin":
        standalone(launch, dict(discovery_env, JAVA_HOME=str(jdk_root)))
        print("PASS: Windows JSPZ JAVA_HOME, no override file")
    else:
        print("SKIP: JAVA_HOME test (java.exe is not under a JDK bin directory)")
    path_env = dict(discovery_env, PATH=str(java.parent) + os.pathsep + discovery_env["PATH"])
    standalone(launch, dict(path_env, JAVA_HOME=str(home / "missing-jdk")))
    print("PASS: Windows JSPZ PATH fallback, no override file")
    override.write_text('"' + str(java) + '"\n', encoding="utf-8-sig")
    standalone(launch, discovery_env)
    override.write_text(str(home / "missing-java.exe") + "\n", encoding="utf-8")
    invalid = subprocess.run(launch, env=path_env, input=PAYLOAD,
                             capture_output=True, timeout=30)
    assert invalid.returncode != 0 and not invalid.stdout
    assert b"invalid conf/jspz-java.path override" in invalid.stderr
    override.unlink()
    print("PASS: Windows JSPZ optional quoted override, invalid override fails closed")

    if args.tls:
        key, cert = home/"cert/key.pem", home/"cert/cert.pem"
        subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
                        "-keyout", str(key), "-out", str(cert)], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        context = ssl.create_default_context(cafile=str(cert))
    config = home / "conf/corny-windows.conf"
    config.write_text(
        "[server_conf]\nserver.name=JSPZTest\nserver.www_root=www\n"
        "server.default_page=index.html\nserver.cgi-bin=cgi-bin\n"
        "server.allow_dir_listning=no\nserver.allow.http.put=no\nserver.allow.http.delete=no\n"
        "server.max_post_data=2097152\nserver.keep_alive.timeout=2000000\n"
        "server.tls.certcrt=cert/cert.pem\nserver.tls.keycrt=cert/key.pem\n[server_conf]\n"
        "[cgi_exec_conf]\n.jspz=[jspz]\n[cgi_exec_conf]\n",
        encoding="utf-8")
    with socket.socket() as reserve:
        reserve.bind(("127.0.0.1", 0))
        port = reserve.getsockname()[1]
    command = [str(ROOT/"bin"/("cornelia_tls.exe" if args.tls else "cornelia_d.exe")),
               "-tls" if args.tls else "-http", "-tls_p" if args.tls else "-p", str(port),
               "-c", str(config)]
    # Test the server-side resolution with no override file. HTTP uses
    # JAVA_HOME; TLS deliberately uses a PATH-only Java configuration.
    server_env = dict(os.environ, CORNELIA_HOME=str(home),
                      PATH=str(java.parent) + os.pathsep + os.environ.get("PATH", ""))
    server_env.pop("CORNY_JSPZ_JAVA", None)
    if args.tls or java.parent.name.lower() != "bin":
        server_env.pop("JAVA_HOME", None)
    else:
        server_env["JAVA_HOME"] = str(jdk_root)
    proc = subprocess.Popen(command, cwd=home, env=server_env,
                            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)

    def request(method, path, body=None):
        connection = (http.client.HTTPSConnection("127.0.0.1", port, timeout=30, context=context)
                      if args.tls else http.client.HTTPConnection("127.0.0.1", port, timeout=30))
        try:
            connection.request(method, path, body=body, headers={"Connection": "close"})
            response = connection.getresponse()
            return response.status, response.read()
        finally:
            connection.close()

    try:
        for i in range(100):
            assert proc.poll() is None, "Cornelia exited at startup"
            try:
                assert request("GET", "/") == (200, b"STATIC")
                break
            except OSError:
                time.sleep(.1)
        else:
            raise TimeoutError("Cornelia did not start")
        assert request("GET", "/test.jspz")[0] == 403
        assert request("GET", "/cgi-bin/test.jspz?name=Alice") == (
            200, b"hello|GET|Alice|0" + TAIL)
        assert request("POST", "/cgi-bin/test.jspz?name=Alice", PAYLOAD) == (200, EXPECTED)
        assert request("HEAD", "/cgi-bin/test.jspz?name=Alice") == (200, b"")
        status, body = request("GET", "/cgi-bin/bad.jspz")
        assert status == 502 and b"compile:" not in body
        print("PASS: Windows JSPZ", "TLS" if args.tls else "HTTP",
              "CGI GET, binary POST, HEAD, static source protection and compile failure")
    finally:
        if proc.poll() is None:
            proc.send_signal(signal.CTRL_BREAK_EVENT)
            try:
                proc.wait(timeout=10)
            except subprocess.TimeoutExpired:
                proc.terminate()
                proc.wait(timeout=5)
                raise AssertionError("Cornelia did not shut down")
