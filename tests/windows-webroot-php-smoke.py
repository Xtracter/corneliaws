#!/usr/bin/env python3
"""Run against a started local Cornelia Windows HTTP server with .php mapped.

From CORNELIA_HOME:
    py -3 tests/windows-webroot-php-smoke.py
    py -3 tests/windows-webroot-php-smoke.py --port 8081

Uses temporary files only; does not change configuration.
"""
import argparse
import http.client
import json
import os
from pathlib import Path
import tempfile
import uuid

PHP = b"""<?php
header('Content-Type: application/json');
echo json_encode([
    'marker' => 'cornelia-webroot-php',
    'method' => $_SERVER['REQUEST_METHOD'],
    'script' => $_SERVER['SCRIPT_NAME'],
    'uri' => $_SERVER['REQUEST_URI'],
    'query' => $_GET['q'] ?? '',
    'post' => $_POST['value'] ?? ''
]);
?>
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=int, default=8080)
    args = parser.parse_args()
    if not Path("www").is_dir() or not Path("cgi-bin").is_dir():
        parser.error("Run from CORNELIA_HOME with the standard www and cgi-bin directories.")

    def request(method, uri, body=None, headers=None):
        conn = http.client.HTTPConnection("127.0.0.1", args.port, timeout=20)
        try:
            conn.request(method, uri, body=body, headers=headers or {})
            resp = conn.getresponse()
            return resp.status, resp.read(), dict(resp.getheaders())
        finally:
            conn.close()

    def expect(method, uri, status, body=None, headers=None):
        actual, payload, response_headers = request(method, uri, body, headers)
        assert actual == status, (method, uri, status, actual, payload[:500])
        assert b"<?php" not in payload, ("PHP source disclosed", uri)
        return payload, response_headers

    name = "corny-php-" + uuid.uuid4().hex
    root_script = Path("www", name + ".php")
    cgi_script = Path("cgi-bin", name + ".php")
    native = Path("www", name + ".cgi")
    exe = Path("www", name + ".exe")
    test_dir = Path("www", name)
    admin_dir = Path("www", "admin")
    admin_existed = admin_dir.exists()
    protected = admin_dir / (name + ".php")
    created = []
    directories = []
    try:
        for path, content in ((root_script, PHP), (cgi_script, PHP),
                              (native, b"not executable"), (exe, b"not executable")):
            with path.open("xb") as file:
                file.write(content)
            created.append(path)
        test_dir.mkdir()
        directories.append(test_dir)
        nested = test_dir / "index.php"
        static = test_dir / "static.html"
        nested.write_bytes(PHP)
        created.append(nested)
        static.write_bytes(b"<h1>static OK</h1>")
        created.append(static)
        if not admin_existed:
            admin_dir.mkdir()
            directories.append(admin_dir)
        with protected.open("xb") as file:
            file.write(PHP)
        created.append(protected)

        for uri in ("/" + root_script.name, "/" + name + "/index.php",
                    "/cgi-bin/" + cgi_script.name):
            payload, _ = expect("GET", uri + "?q=hello%20world", 200)
            result = json.loads(payload)
            assert result == {
                "marker": "cornelia-webroot-php",
                "method": "GET",
                "script": uri,
                "uri": uri + "?q=hello%20world",
                "query": "hello world",
                "post": "",
            }, result
            payload, _ = expect("POST", uri, 200, b"value=hello+php",
                                {"Content-Type": "application/x-www-form-urlencoded"})
            result = json.loads(payload)
            assert result["method"] == "POST" and result["post"] == "hello php", result
            payload, _ = expect("HEAD", uri, 200)
            assert not payload, ("HEAD returned body", uri)
            expect("OPTIONS", uri, 204)
        assert expect("GET", "/" + name + "/static.html", 200)[0] == b"<h1>static OK</h1>"
        expect("GET", "/" + name + "/missing.php", 404)
        expect("GET", "/" + native.name, 403)
        expect("GET", "/" + exe.name, 403)
        expect("GET", "/cgi-bin/" + name + "/index.php", 403)
        expect("GET", "/" + name + "/../" + root_script.name, 400)
        expect("GET", "/" + name + "/%2e%2e/" + root_script.name, 400)

        # Default configuration protects /admin. A missing password database
        # can fail closed with 403 rather than issue a 401 challenge.
        status, payload, _ = request("GET", "/admin/" + protected.name)
        assert status in (401, 403), ("/admin", status, payload[:200])
        assert b"<?php" not in payload and b"cornelia-webroot-php" not in payload

        hardlink = test_dir / "hardlink.php"
        try:
            os.link(nested, hardlink)
        except OSError as exc:
            print("Hard-link check skipped:", exc)
        else:
            created.append(hardlink)
            expect("GET", "/" + name + "/hardlink.php", 403)
            hardlink.unlink()
            created.remove(hardlink)

        with tempfile.TemporaryDirectory() as outside:
            foreign = Path(outside, "outside.php")
            foreign.write_bytes(PHP)
            link = test_dir / "link.php"
            folder_link = test_dir / "dirlink"
            for target, alias, is_dir, uri in (
                (foreign, link, False, "/" + name + "/link.php"),
                (Path(outside), folder_link, True, "/" + name + "/dirlink/outside.php"),
            ):
                try:
                    alias.symlink_to(target, target_is_directory=is_dir)
                except OSError as exc:
                    print("Symlink check skipped:", exc)
                else:
                    try:
                        expect("GET", uri, 403)
                    finally:
                        if is_dir and os.name == "nt":
                            os.rmdir(alias)
                        else:
                            alias.unlink()
        print("PASS: web-root PHP, CGI PHP, GET/POST/HEAD/OPTIONS, query, static, auth and path protections")
    finally:
        for path in reversed(created):
            path.unlink(missing_ok=True)
        for directory in reversed(directories):
            directory.rmdir()


if __name__ == "__main__":
    main()
