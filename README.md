# CorneliaWS
<img src="http://crazedout.com/corneliasws/images/banner.png"/><br/>

A small, lightweight native C99 web server for Linux and Windows.
Created by Fredrik Roos (CrazedoutSoft, 2022).

Cornelia is designed to be easy to build, configure and run locally, without
a large application-server framework. Linux and Windows share the HTTP,
configuration and authentication core, with native platform-specific I/O.

## Quick start

Choose your platform. The following steps start an HTTP development server
on port 8080 without requiring administrator or root privileges.

### Linux (Ubuntu / Debian)

Install GCC, Make, the development libraries and Git:

```sh
sudo apt update
sudo apt install git build-essential libssl-dev zlib1g-dev
git clone https://github.com/Xtracter/corneliaws.git
cd corneliaws
./build_all
```

Edit `conf/corny.conf` (for example, with `nano conf/corny.conf`).
Set the following existing properties, preserving the rest of the file.
The checked-in configuration may use ports 80/443; use these unprivileged
ports instead and keep the legacy write endpoints disabled:

```ini
server.port=8080
server.tls.port=8443
server.allow.http.put=no
server.allow.http.delete=no
```

From the repository root, set the installation directory and start HTTP:

```sh
export CORNELIA_HOME="$(pwd)"
LD_LIBRARY_PATH="$CORNELIA_HOME/openssl:$CORNELIA_HOME/libz${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
  bin/cornelia.sh start http
```

Open [http://127.0.0.1:8080/](http://127.0.0.1:8080/) in your browser.

The server runs in the background. Check its status or stop it:

```sh
bin/cornelia.sh status http
bin/cornelia.sh stop http
```

If startup fails, check `log/http-error.log` and whether port 8080 is
already in use. Linux can listen on all network interfaces: keep the
development server on a trusted network and restrict access with your
firewall. Do not start it with sudo.

Set `CORNELIA_HOME` again in any new terminal. The
`LD_LIBRARY_PATH` assignment applies only to the launch command, allowing
Cornelia to use its bundled libraries without changing the libraries used
by other programs. Do not copy those libraries into system directories.

Optional: install `python3` and `openssl` for the regression tests and
certificate tooling. For TLS, configure your own certificate and private
key in `conf/corny.conf` using `server.tls.certcrt` and
`server.tls.keycrt`, then repeat the launch command with `start tls`
instead of `start http`. Use `stop tls` to stop it. The older SSL mode is
deprecated. To build an HTTP-only web executable, use `./build_all nossl`
(libcrypto is still required); `./build_all` restores the full build.

### Windows (64-bit Windows 10/11)

You need Git and a native 64-bit **MinGW-w64 GCC** with its toolchain on
PATH. Open **Windows Command Prompt (cmd.exe)**; no MSYS2 terminal is needed.
Check that GCC is available:

```bat
gcc --version
gcc -dumpmachine
```

The target should be 64-bit Windows (for example, `x86_64-w64-mingw32`).
If GCC is not found, add your compiler's `bin` directory to PATH.

Clone, build and run:

```bat
git clone https://github.com/Xtracter/corneliaws.git
cd corneliaws
build.cmd
bin\cornelia-windows.cmd http
```

Open [http://127.0.0.1:8080/](http://127.0.0.1:8080/) or try the
[native CGI demo](http://127.0.0.1:8080/cgi-bin/hello-win.cgi).

Press Ctrl+C in the server's Command Prompt to stop it.

The default `build.cmd` builds the HTTP server, password utility, JSPZ
launcher and CGI demo. No Make, MSYS2, OpenSSL SDK or Java is required for
this HTTP build. The Windows launcher sets `CORNELIA_HOME` automatically
and starts the server using `conf\corny-windows.conf`. Windows listens on
loopback only.

If you prefer GNU Make (including native GNU Make 3.80), the equivalent
build from CMD is:

```bat
make PLATFORM=windows
```

If your Make executable is called `mingw32-make`, use that name instead.

**Optional HTTPS:** TLS requires a matching 64-bit MinGW-w64 OpenSSL SDK
(headers and import libraries) and its runtime DLLs. If the SDK is not
already in the compiler's search paths, set `OPENSSL_DIR` to its root
directory (containing `include` and `lib`). For example, from CMD:

```bat
set "OPENSSL_DIR=C:\path\to\openssl-sdk"
build.cmd tls
```

Put the matching OpenSSL DLLs on PATH or beside
`bin\cornelia_tls.exe`. Configure your own certificate and private key
in `conf\corny-windows.conf`, then launch:

```bat
bin\cornelia-windows.cmd tls
```

The default HTTPS port is 8443. See [Windows setup](docs/WINDOWS.md) for
certificate creation and additional troubleshooting. MSYS2 UCRT64 is an
optional way to obtain GCC and OpenSSL, not a requirement for Cornelia.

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
- Quick Start ports: HTTP 8080 and TLS 8443. Linux ports are set in
  `conf/corny.conf`; the checked-in configuration may use 80/443.
  Windows defaults to 8080/8443 (legacy Linux SSL: 8444).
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
