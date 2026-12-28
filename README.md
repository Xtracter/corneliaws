# CorneliaWS

A small, lightweight native C99 web server for Linux and Windows.
Created by Fredrik Roos (CrazedoutSoft, 2022).

Cornelia is designed to be easy to build, configure and run locally, without
a large application-server framework. Linux and Windows share the HTTP,
configuration and authentication core, with native platform-specific I/O.

## Quick start

### Linux (Ubuntu)

```sh
sudo apt update
sudo apt install build-essential libssl-dev zlib1g-dev python3 openssl
git clone https://github.com/Xtracter/corneliaws.git
cd corneliaws
./build_all
export CORNELIA_HOME="$(pwd)"
bin/cornelia.sh start http
```

Open [http://localhost:8080](http://localhost:8080).

Use `bin/cornelia.sh stop http` to stop the HTTP server. The launcher also
supports TLS (`start tls`, `stop tls`) and status. Configure your own
certificate and private key before starting TLS. The older SSL mode is
deprecated.

For an HTTP-only web build, use `make nossl`; libcrypto is still needed for
password verification. Use `make webs` to restore the TLS build.
Do not install bundled OpenSSL libraries into system library directories.
The startup scripts and test harnesses provide their local library path.

### Windows (64-bit Windows 10/11)

Install [MSYS2](https://www.msys2.org/) and open its **UCRT64** terminal.
Install the native build dependencies:

```sh
pacman -Syu
# Reopen UCRT64 if instructed, then continue:
pacman -S --needed make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-openssl
git clone https://github.com/Xtracter/corneliaws.git
cd corneliaws
make -f makefile.windows -B http tls cgi-demo cgi-test
```

From Windows Command Prompt in the checkout:

```bat
bin\cornelia-windows.cmd http
```

Open [http://127.0.0.1:8080](http://127.0.0.1:8080).
Stop with Ctrl+C. TLS requires matching OpenSSL DLLs and a local
certificate/key. See [Windows setup](docs/WINDOWS.md) for details.
The Windows server runs natively; no WSL or MSYS runtime is required.

## Features

| Feature | Linux | Windows |
| --- | --- | --- |
| HTTP, TLS, Basic authentication, keep-alive | Yes | Yes |
| Static content | Yes | Yes |
| CGI | Existing streaming implementation | Native and explicitly mapped interpreters |
| JSPZ (simple JSP-style Java templates) | Original C launcher | Native launcher + Java renderer |
| Directory listing, virtual hosts, proxy, custom endpoints | Yes | Not implemented |
| FTP/FTPS | Experimental | Not implemented |
| PUT/DELETE | Legacy REST implementation; disable pending review | Optional isolated HTTPS-only store |
| Listener | Configurable | Loopback only |

Java is optional: ordinary HTTP, TLS and CGI do not require a JDK.
On Windows, JSPZ discovers Java via an optional override, JAVA_HOME or PATH.

## Configuration

- Linux: `conf/corny.conf`; Windows: `conf/corny-windows.conf`.
- Default HTTP port: 8080; TLS: 8443 (legacy Linux SSL: 8444).
- Default document root: `www/`. Edit or remove demo content as needed.
  Linux directory-listing icons are served from `/res`; keep or relocate
  that directory if changing the document root.
- `CORNELIA_HOME` identifies the installation directory.
- Enable CGI interpreters only where installed and intended.
- Set both `server.allow.http.put=no` and `server.allow.http.delete=no`
  unless deliberately enabling the reviewed Windows store. Linux's legacy
  write implementation is different and should remain disabled.

### Linux-specific development features

Set the CORS response policy in `conf/Access-Control-Allow.txt`. The
historical wildcard origin default is inappropriate for public or sensitive
applications; review the setting before using browser clients.

Linux virtual file endpoints can be configured in the `[virtual_files]`
section (example: `/myendpoint / my_response_file.pl`), or with a
command-line argument such as
`-uep:/myendpoint%file:myjson.js%application/json`.
The default endpoint content type is application/json if omitted.

The legacy proxy option supports mappings such as
`-proxy:local_nickname=example.com:443:ssl`; the incoming listener must be
HTTP, while the upstream may be HTTP or HTTPS. The hostname `all` forwards
all requests. These development routes require further security and
interoperability review; do not use them to enforce authorization.

## Documentation

- [Authentication and password migration](docs/AUTH.md)
- [CGI configuration and programming](docs/CGI.md)
- [JSPZ on Linux and Windows](docs/JSPZ.md)
- [Windows build, TLS and troubleshooting](docs/WINDOWS.md)
- [Windows authenticated upload store](docs/UPLOAD.md)
- [Experimental Linux FTP/FTPS](docs/FTP.md)

## Regression tests

Run tests from the repository root with Python 3 and OpenSSL CLI available.
They use temporary sites, credentials and ports rather than your real server.

Linux (after a full build):

```sh
make cgi-test cgi-parser-test
python3 tests/linux-smoke.py
python3 tests/linux-smoke.py --tls
python3 tests/linux-maintenance-smoke.py
python3 tests/linux-maintenance-smoke.py --tls
python3 tests/auth-smoke.py
python3 tests/auth-smoke.py --tls
```

The Linux maintenance suite covers bounded, escaped directory listings,
MIME selection and virtual-host behavior. Auth tests cover HTTP request
rejection and response framing.

For native Windows tests, see [Windows setup](docs/WINDOWS.md).
For optional JSPZ tests, see [JSPZ](docs/JSPZ.md).

## Security and project status

Cornelia is a development server, not a production-security-certified
release. Windows is intentionally loopback-only; do not expose it through
a public reverse proxy. Linux legacy routing, CGI filesystem safety,
FTP/FTPS, resource limits and public deployment require further review.
Use trusted local administrators and trusted CGI/JSPZ code; do not run the
server with elevated privileges.

Authentication uses PBKDF2-HMAC-SHA256 on both platforms. Old DES password
records must be regenerated. Use your own certificates and private keys,
and never commit local credentials, keys, logs or uploads. Rotate any
secrets previously committed to Git; removing them from the current tree
does not remove them from history.

Project: [github.com/Xtracter/corneliaws](https://github.com/Xtracter/corneliaws)
