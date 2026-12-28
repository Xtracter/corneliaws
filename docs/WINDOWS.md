# Windows native server

64-bit Windows 10/11, C99, Winsock2. A native executable runs without WSL
or Cygwin. Windows binds to 127.0.0.1 by default; the administrator can
select another local IPv4 address or 0.0.0.0.

## Build and start

Follow the native GCC Quick Start in the [README](../README.md).
MSYS2 UCRT64 is optional. From CMD, use `build.cmd` for HTTP only
or `build.cmd all` for HTTP and TLS. With Make installed, use the
same targets as on Linux:

```sh
make all cgi-test
```

The CGI demo and test fixture are always rebuilt natively; a Linux CGI
fixture cannot run on Windows. `make -B` also forces server recompilation. The HTTP binary needs only system/UCRT DLLs.
For TLS, put the matching OpenSSL DLLs from the UCRT64 installation
on PATH or beside bin/cornelia_tls.exe. Use the actual installed DLL
names rather than assuming a fixed OpenSSL version. For example, from
CMD if MSYS2 is installed in its default location:

```bat
set "PATH=C:\msys64\ucrt64\bin;%PATH%"
bin\cornelia-windows.cmd http
```

Open http://127.0.0.1:8080/ or the native CGI demo at
http://127.0.0.1:8080/cgi-bin/hello-win.cgi. Stop with Ctrl+C.

## HTTPS

If you do not already have a trusted local-development certificate,
create one from PowerShell with OpenSSL on PATH. Do not overwrite an
existing working pair unintentionally.

```powershell
New-Item -ItemType Directory -Force cert
openssl req -x509 -newkey rsa:2048 -sha256 -nodes -days 365 `
  -keyout cert/windows-key.pem -out cert/windows-cert.pem `
  -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
```

In MSYS2 Bash prepend `MSYS2_ARG_CONV_EXCL="*"` and use Bash line
continuations instead of PowerShell backticks. Use restricted local
permissions for the private key; never commit it or use a published key.

In CMD:

```bat
bin\cornelia-windows.cmd tls
curl.exe --cacert cert\windows-cert.pem "https://localhost:8443/cgi-bin/hello-win.cgi?hello=tls"
```

Do not disable certificate verification globally. Use [AUTH.md](AUTH.md)
for password setup and [UPLOAD.md](UPLOAD.md) if enabling the optional
HTTPS-only store.

## Configuration

Edit conf/corny-windows.conf. Use `server.bind.address=127.0.0.1` for
local development, or `server.bind.address=0.0.0.0` for all IPv4 interfaces
(a specific assigned local IPv4 address is supported too). Restart HTTP/TLS
after changing this setting; restrict LAN access with Windows Firewall.
See the [README](../README.md) for details. See [CGI configuration](CGI.md) for native
and interpreter mappings, and [JSPZ](JSPZ.md) for the default Java
launcher mapping and discovery rules. The config is re-read by connection
workers; restart for port changes. Treat configuration as trusted local
input. Unconfigured /admin and /rest are denied.

## Architecture and limits

- Windows still uses a pointer-sized SOCKET and process-per-connection
  worker launched with CreateProcess/WSADuplicateSocket. The HTTP parser,
  body framing, socket_write and TLS transport are shared with Linux.
- `src/windows_cgi.c` resolves a CGI program through a canonical Windows
  file handle, verifies that it is the intended file directly inside the
  CGI directory, rejects reparse points and hardlinks, checks the configured realms,
  and creates a suspended child. It assigns it to a nested Windows Job
  Object so timeout and shutdown terminate the CGI and its descendants.
- The child inherits **only** its three standard handles. It receives
  fresh, sorted CGI environment variables (including raw QUERY_STRING,
  CONTENT_LENGTH, CONTENT_TYPE, REQUEST_METHOD, SCRIPT_FILENAME,
  REQUEST_URI, SERVER_PORT, HTTPS and HTTP_ headers). The server's
  arbitrary environment is not inherited. HTTP_PROXY, Authorization,
  Proxy-Authorization and hop-by-hop fields are omitted. Ambiguous
  duplicate mapped header names are rejected.
- Binary anonymous pipes connect stdin and stdout; a writer thread feeds
  the already-bounded request body while stdout is drained. This avoids
  the full-pipe deadlock that occurs when writing the whole POST first.
- The child stdout is collected in memory, up to 8 MiB including headers,
  then validated by `src/cgi_response.c`. This is intentionally buffered:
  the response is sent only after successful child exit and valid headers.
  It is not yet a streaming CGI implementation.
- Corrupt or excessive output, nonzero process exit or launch failure
  gives 502. A 15-second execution deadline gives 504. The nested job
  limits a CGI process tree to eight processes; the listener retains
  its 64-client-worker limit. Oversized CGI POSTs give 413; the compile-time
  ceiling is 2 MiB even if the config is higher.
- Status, Location, Content-Type and multiple Set-Cookie headers work.
  Server-owned response framing uses computed Content-Length; CGI-supplied
  Content-Length/hop-by-hop fields cannot override it. Transfer-Encoding
  from a CGI child is rejected. HEAD, 204, 205, 304 and keep-alive are handled.
  An HTTP/1.1 bounded CGI POST may use Expect: 100-continue.
- No CGI gzip on Windows yet; the existing Linux streaming/gzip pipeline
  is unchanged. PUT/DELETE are available only in the optional dedicated
  upload store described in [UPLOAD.md](UPLOAD.md); neither can modify www or CGI.
  No request-body chunk decoding, directory listing, FTP/FTPS, virtual routes or proxy.

**Security boundary:** this is a development server with loopback as the
default bind address; enabling network access does not certify it for
production use.
CGI programs are executable code running with the same Windows account as
Cornelia, not sandboxed. They can do whatever that account can do. Do not
put untrusted executables in cgi-bin or run the server as Administrator.
Review security before public exposure, including through a reverse proxy.
Browser-origin requests
to local CGI are possible even without CORS. Do not place sensitive write
operations in CGI routes without application authorization and CSRF protection. Only ordinary ASCII
URL path names and ordinary local filesystem paths are supported.

See Microsoft Learn for Windows handle inheritance, environment blocks
and nested job objects:
- https://learn.microsoft.com/en-us/windows/win32/procthread/creating-processes
- https://learn.microsoft.com/en-us/windows/win32/procthread/changing-environment-variables
- https://learn.microsoft.com/en-us/windows/win32/procthread/nested-jobs

After completed handlers, Windows performs a bounded connection-close
drain (250 ms, 64 KiB); rejected body bytes are not interpreted as another
request. Slow or oversized rejected bodies may still be interrupted.

## Regression tests

Run from the repository root in a native Windows CMD, with Python 3 and
matching OpenSSL CLI/DLLs available. Do not start the real server for
these tests. Use `make test` or `build.cmd test` to build and run the
core suite, or run the individual tests below after `make all cgi-test`.

```bat
py -3 tests\windows-smoke.py
py -3 tests\windows-smoke.py --tls
py -3 tests\windows-cgi-smoke.py
py -3 tests\windows-cgi-smoke.py --tls
py -3 tests\auth-smoke.py
py -3 tests\auth-smoke.py --tls
py -3 tests\windows-upload-smoke.py
```

See [JSPZ tests](JSPZ.md) for the optional Java suites. Tests use temporary
roots and ports. Symlink tests may skip if Windows lacks permission.
The CGI suite includes a deliberate timeout and tests native and explicit
Python interpreter execution, binary POST, concurrent pipes, headers,
HEAD, keep-alive, error and resource limits, path isolation and workers.
The fixture belongs in tests, not the deployed CGI directory.

## Troubleshooting

- 502: inspect log/error.log and log/cgi-error.log.
- Windows error 193: check that the CGI or interpreter is a Windows
  executable rather than a Linux binary.
- TLS startup failure: verify the configured certificate/key and matching
  UCRT64 OpenSSL DLLs. Do not mix DLLs from different OpenSSL builds.
- 401: check the configured realm and PBKDF2 password file.
- JSPZ errors: verify JDK discovery and the CGI mapping in [JSPZ.md](JSPZ.md).
