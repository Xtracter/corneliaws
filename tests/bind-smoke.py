#!/usr/bin/env python3
"""Verify IPv4 binding with temporary sites on Linux or Windows.

Runs HTTP by default, TLS with --tls (requires OpenSSL CLI).
Use --address LOCAL_IPV4 if automatic local interface discovery fails.
No external destination is contacted; wildcard tests briefly listen on all
interfaces using a temporary site containing no real data or credentials.
"""
import argparse
import http.client
import ipaddress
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
BODY = b"Cornelia bind smoke test\n"


def local_ip(explicit):
    candidates = [explicit] if explicit else []
    if not explicit:
        try:
            candidates = [a[4][0] for a in socket.getaddrinfo(
                socket.gethostname(), None, socket.AF_INET)]
        except OSError:
            pass
    for candidate in candidates:
        try:
            ip = ipaddress.IPv4Address(candidate)
            if ip.is_loopback or ip.is_unspecified or ip.is_multicast:
                continue
            with socket.socket() as sock:
                sock.bind((str(ip), 0))
            return str(ip)
        except (OSError, ValueError):
            continue
    if explicit:
        raise SystemExit("--address must be an assigned non-loopback IPv4 address")
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tls", action="store_true")
    parser.add_argument("--address")
    args = parser.parse_args()
    lan = local_ip(args.address)
    other = lan
    if not other:
        # Some test environments have only a loopback interface. A second
        # loopback address still verifies wildcard and specific-address binding.
        try:
            with socket.socket() as sock:
                sock.bind(("127.0.0.2", 0))
            other = "127.0.0.2"
        except OSError:
            pass
        print("SKIP: non-loopback HTTP auth check; supply --address on a LAN host")
    binary = ROOT / "bin" / (
        ("cornelia_tls.exe" if args.tls else "cornelia_d.exe")
        if WINDOWS else "cornelia_d"
    )
    if not binary.is_file():
        raise SystemExit("Build the corresponding server binary first")
    with tempfile.TemporaryDirectory(prefix="cornelia-bind-") as directory:
        home = Path(directory)
        (home / "conf").mkdir()
        # Copy only error-response templates, never real passwords or keys.
        for template in (ROOT / "conf").glob("*.txt"):
            shutil.copyfile(template, home / "conf" / template.name)
        (home / "www/admin").mkdir(parents=True)
        (home / "log").mkdir()
        fixture = ROOT / "tests/cgi-fixture.cgi"
        cgi = WINDOWS and fixture.is_file()
        if cgi:
            (home / "cgi-bin").mkdir()
            shutil.copyfile(fixture, home / "cgi-bin/fixture.cgi")
        elif WINDOWS:
            print("SKIP: CGI address metadata; build.cmd cgi-test first")
        (home / "www/index.html").write_bytes(BODY)
        (home / "www/admin/index.html").write_bytes(b"Protected fixture")
        cert, key = home / "cert.pem", home / "key.pem"
        context = None
        if args.tls:
            san = "IP:127.0.0.1" + (",IP:" + other if other else "")
            subprocess.run(
                ["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes",
                 "-days", "1", "-subj", "/CN=localhost",
                 "-addext", "subjectAltName=" + san,
                 "-out", str(cert), "-keyout", str(key)], check=True,
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            context = ssl.create_default_context(cafile=str(cert))

        env = dict(os.environ, CORNELIA_HOME=str(home))
        if not WINDOWS:
            paths = [str(ROOT / "openssl"), str(ROOT / "libz")]
            if env.get("LD_LIBRARY_PATH"):
                paths.append(env["LD_LIBRARY_PATH"])
            env["LD_LIBRARY_PATH"] = os.pathsep.join(paths)
        config = home / "conf/bind.conf"
        command = [str(binary), "-tls" if args.tls else "-http", "-c", str(config)]

        def write_config(directive, port):
            config.write_text(f"""[server_conf]
server.name=Bind smoke
{directive}
server.port={port}
server.tls.port={port}
server.tls.certcrt={cert.as_posix()}
server.tls.keycrt={key.as_posix()}
server.www_root=www
server.default_page=index.html
server.cgi-bin={"/cgi-bin/" if not WINDOWS else "cgi-bin"}
server.allow_dir_listning=no
server.keep_alive.timeout=1000000
server.max.keep_alive.requests=10
server.max_post_data=100000
server.allow.http.put=no
server.allow.http.delete=no
server.logfile=log/corny.log
[server_conf]
[content_type_conf]
.html=text/html
[content_type_conf]
[auth_conf]
auth.realms=admin
auth.admin.path=/admin
auth.admin.users=missing.passwd
[auth_conf]
""" + ("[cgi_exec_conf]\n.cgi=[native]\n[cgi_exec_conf]\n" if cgi else ""),
                              encoding="ascii")

        def port_number():
            with socket.socket() as sock:
                sock.bind(("0.0.0.0", 0))
                return sock.getsockname()[1]

        def request(host, port, path="/", expected=200):
            if args.tls:
                con = http.client.HTTPSConnection(host, port, context=context, timeout=2)
            else:
                con = http.client.HTTPConnection(host, port, timeout=2)
            try:
                con.request("GET", path, headers={"Connection": "close"})
                r = con.getresponse()
                data = r.read()
                assert r.status == expected, (host, path, r.status, expected)
                if path == "/" and expected == 200:
                    assert data == BODY, data
                return data
            finally:
                con.close()

        def refused(host, port):
            try:
                with socket.create_connection((host, port), timeout=1):
                    pass
            except OSError:
                return
            raise AssertionError(f"Unexpected connection to {host}:{port}")

        def check(directive, addresses, denied=()):
            port = port_number()
            write_config(directive, port)
            with (home / "server.log").open("wb") as log:
                options = ({"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP}
                           if WINDOWS else {"start_new_session": True})
                proc = subprocess.Popen(command, cwd=home, env=env,
                                        stdout=log, stderr=log, **options)
                try:
                    for _ in range(100):
                        assert proc.poll() is None, "Server exited at startup"
                        try:
                            request(addresses[0], port)
                            break
                        except OSError:
                            time.sleep(.05)
                    else:
                        raise AssertionError("Server did not start")
                    for host in addresses:
                        request(host, port)
                        if cgi:
                            data = request(host, port, "/cgi-bin/fixture.cgi")
                            values = dict(line.split(b"=", 1) for line in data.splitlines())
                            assert values[b"SERVER_ADDR"] == host.encode(), values
                            assert values[b"SERVER_PORT"] == str(port).encode(), values
                            if not host.startswith("127."):
                                assert values[b"REMOTE_ADDR"].decode() == host, values
                        # Missing credentials cause a challenge on loopback or TLS,
                        # but remote plaintext auth must be rejected before challenge.
                        request(host, port, "/admin/index.html",
                                401 if args.tls or host.startswith("127.") else 403)
                    for host in denied:
                        refused(host, port)
                except BaseException:
                    log.flush()
                    print((home / "server.log").read_text(errors="replace"))
                    raise
                finally:
                    if proc.poll() is None:
                        if WINDOWS:
                            proc.send_signal(signal.CTRL_BREAK_EVENT)
                        else:
                            proc.terminate()
                        try:
                            proc.wait(timeout=8)
                        except subprocess.TimeoutExpired:
                            proc.kill()
                            proc.wait()
            assert proc.returncode == 0, proc.returncode
            print("PASS:", directive or "legacy config (no bind property)")

        loop = "127.0.0.1"
        all_local = [loop] + ([other] if other else [])
        check("server.bind.address=" + loop, [loop], [other] if other else [])
        check("server.bind.address=0.0.0.0", all_local)
        if other:
            check("server.bind.address=" + other, [other], [loop])
        else:
            print("SKIP: no second local IPv4 address available")
        check("", [loop] if WINDOWS else all_local, [other] if WINDOWS and other else [])

        invalid = ["server.bind.address=", "server.bind.address=localhost",
                   "server.bind.address=::1", "server.bind.address=256.0.0.1",
                   "server.bind.address=127.1", "server.bind.address=127.00.0.1",
                   "server.bind.address=127.0.0.1 ",
                   " server.bind.address=127.0.0.1",
                   "server.bind.address",
                   "server.bind.address=127.0.0.1\nserver.bind.address=0.0.0.0"]
        for directive in invalid:
            port = port_number()
            write_config(directive, port)
            result = subprocess.run(command, cwd=home, env=env,
                                    capture_output=True, timeout=5)
            assert result.returncode != 0, (directive, result.stdout)
            assert b"server.bind.address" in result.stderr, result.stderr
            refused(loop, port)
        print("PASS: malformed and duplicate bind settings rejected")

        # A valid but unavailable local address must fail, never silently
        # fall back to wildcard. TEST-NET-1 is normally not assigned locally.
        unavailable = "192.0.2.1"
        try:
            with socket.socket() as sock:
                sock.bind((unavailable, 0))
        except OSError:
            port = port_number()
            write_config("server.bind.address=" + unavailable, port)
            result = subprocess.run(command, cwd=home, env=env,
                                    capture_output=True, timeout=5)
            assert result.returncode != 0, result.stdout
            refused(loop, port)
            print("PASS: unavailable address fails without fallback")
        else:
            print("SKIP: TEST-NET address is locally assigned")


if __name__ == "__main__":
    main()
