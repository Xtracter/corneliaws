# CorneliaWS — Windows native preview 4 (authenticated file store)

Baseline Git commit: `7903cc0b8cce24fd0ae3d327583349939df06462` (New cert fix).
Preview 4 extends the verified Windows preview 3 with a dedicated HTTPS-only authenticated store. See [UPLOAD.md](UPLOAD.md) for setup, limits and tests. The cross-platform password format is documented in [AUTH.md](AUTH.md).
Target: 64-bit Windows 10/11, C99, Winsock2. No WSL, Cygwin or MSYS runtime needed.

## Upgrade from your working preview 3

1. Stop Cornelia with Ctrl+C. Back up your modified configuration.
2. Extract the update into your existing `windows-port` checkout. It
   contains only updated source, tests and native binaries, not existing
   site files, keys, passwords, or OpenSSL DLLs.
3. Keep your existing `cert/windows-cert.pem` and `cert/windows-key.pem`,
   plus the matching preview 3 `libssl-3-x64.dll` and `libcrypto-3-x64.dll`.
4. Keep your existing admin password file. Follow [UPLOAD.md](UPLOAD.md) only if you want to enable the new write methods, then start
   from Command Prompt:

   ```bat
   bin\cornelia-windows.cmd tls
   ```

Local HTTP is still available with `bin\cornelia-windows.cmd http`.

Open these URLs:

- http://127.0.0.1:8080/ — existing static homepage
- http://127.0.0.1:8080/cgi-bin/hello-win.cgi
- http://127.0.0.1:8080/cgi-bin/hello-win.cgi?name=Fredrik

The CGI demo prints the request method, raw query string, HTTPS state, port
and script name. Test POST from a second CMD window:

```powershell
curl.exe -X POST -H "Content-Type: text/plain" --data-binary "Hello from Fredrik" http://127.0.0.1:8080/cgi-bin/hello-win.cgi
```

The example echoes the POST bytes exactly. You can also send a binary file
with `--data-binary "@file.bin"`. The server does not itself write POST data
into www; CGI programs are responsible for their own application behavior.

## HTTPS

```powershell
.\bin\cornelia-windows.cmd tls
curl.exe --cacert cert/windows-cert.pem "https://localhost:8443/cgi-bin/hello-win.cgi?hello=tls"
```

Use the certificate you created for preview 1. If you have not made a
local-development certificate, create a new pair from PowerShell with
OpenSSL available (e.g. MSYS2 UCRT64 or Git for Windows):

```powershell
New-Item -ItemType Directory -Force cert
openssl req -x509 -newkey rsa:2048 -sha256 -nodes -days 365 `
  -keyout cert/windows-key.pem -out cert/windows-cert.pem `
  -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
```

In MSYS2 Bash use `MSYS2_ARG_CONV_EXCL="*"` before `openssl` and use Bash
backslash line continuations (not PowerShell backticks). Do not use the Git
repository's example private key or disable verification globally.

## Configuration

The default Windows configuration, `conf/corny-windows.conf`, contains:

```ini
[server_conf]
server.cgi-bin=cgi-bin
server.max_post_data=2097152
# other server properties ...
[server_conf]

[cgi_exec_conf]
.cgi=[native]
.exe=[native]
# optional interpreter examples:
# .php=C:/php/php-cgi.exe
# .py=C:/Python313/python.exe
[cgi_exec_conf]
```

- A **flat** directory of trusted CGI files is configured separately from
  `www`, relative to CORNELIA_HOME; URL routing is always `/cgi-bin/<filename>`.
- `[native]` is for compiled Windows PE executables with .cgi or .exe
  extensions. Existing Linux test.cgi/img.cgi files are ELF executables;
  they need native recompilation, not just renaming. The included
  hello-win.cgi is already compiled for Windows. It does not replace the
  Linux programs.
- An optional interpreter mapping uses an absolute path to the interpreter
  executable, without quotes or extra arguments. Paths containing spaces
  are supported. Add the mapping only when the interpreter is installed.
  For example, install a maintained PHP version, uncomment/adjust the .php
  mapping and copy a trusted file into `cgi-bin/example.php`. Then use
  /cgi-bin/example.php. PHP and Python interpreter compatibility must still
  be verified on Windows; the package does not install either interpreter.
- Do not use `[shell]` on Windows. The CGI process is created directly;
  no cmd.exe, PowerShell, PATH search, or user-supplied command-line arguments.
- Configured authentication realms use Basic authentication with the new
  PBKDF2 password format. Unconfigured /admin and /rest remain denied.
  CGI is disabled if the CGI mappings are removed.
- CGI programs must be kept outside the static document root. Mapped
  extensions are denied by static serving, including mapped .php files.
  No public bind: this preview listens only on 127.0.0.1.
- The existing config is re-read by each connection worker; restart for
  port changes. Treat the configuration as trusted local input.

## Build with your own GCC

Install MSYS2 from https://www.msys2.org/ and use its **UCRT64** terminal.
Update the packages and install native compiler, make and OpenSSL:

```bash
pacman -Syu
# Reopen UCRT64 if pacman tells you to.
pacman -S --needed make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-openssl
cd /c/Users/YourName/GIT/corneliaws
make -f makefile.windows clean
make -f makefile.windows http tls cgi-demo cgi-test
cp /ucrt64/bin/libssl-3-x64.dll /ucrt64/bin/libcrypto-3-x64.dll bin/
```

The HTTP binary needs only Windows system/UCRT DLLs. TLS uses matching
Windows OpenSSL DLLs; the old Linux .so files are never linked on Windows.
Both binaries include CGI. The Linux makefile is unchanged.

Compile your own native CGI with GCC:

```bash
gcc -std=c99 -O2 cgi-bin/hello-win.c -o cgi-bin/hello-win.cgi
```

When a CGI reads/writes arbitrary bytes on Windows, set the C runtime stdin
and stdout streams to binary mode with _setmode (see hello-win.c).
Write CGI headers, a blank line, then the body. Stderr goes separately to
`log/cgi-error.log` (or NUL if logging cannot be opened).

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
  upload store described in UPLOAD.md; neither can modify www or CGI.
  No request-body chunk decoding, directory listing, FTP/FTPS, virtual routes or proxy.

**Security boundary:** this remains a loopback-only development preview.
CGI programs are executable code running with the same Windows account as
Cornelia, not sandboxed. They can do whatever that account can do. Do not
put untrusted executables in cgi-bin, run the server as Administrator, or
expose the listener through a public reverse proxy. Browser-origin requests
to local CGI are possible even without CORS. Do not place sensitive write
operations in CGI routes without application authorization and CSRF protection. Only ordinary ASCII
URL path names and ordinary local filesystem paths are supported.

See Microsoft Learn for Windows handle inheritance, environment blocks
and nested job objects:
- https://learn.microsoft.com/en-us/windows/win32/procthread/creating-processes
- https://learn.microsoft.com/en-us/windows/win32/procthread/changing-environment-variables
- https://learn.microsoft.com/en-us/windows/win32/procthread/nested-jobs

## Verify on your Windows computer

From a normal Windows console (Python 3 installed):

```powershell
py -3 tests/windows-smoke.py
py -3 tests/windows-cgi-smoke.py
py -3 tests/windows-cgi-smoke.py --tls
```

The tests use separate temporary roots and ports and do not modify real
data/config. TLS tests need openssl.exe in PATH. The CGI smoke suite takes
at least 15 seconds because it includes an intentional timeout.
It tests direct native CGI, explicit Python interpreter execution, binary
POST, large concurrent stdin/stdout, status, cookie and redirect headers,
HEAD, keep-alive, bad headers, nonzero exit, size and time limits, attempted
script access outside the directory, and concurrent workers. The fixture
executable stays in tests; it should **not** be deployed to the real cgi-bin.

If you get 502, examine `log/error.log` and `log/cgi-error.log`.
A Windows error 193 generally means the requested executable is not a
Windows application (for example one of the checked-in Linux CGI binaries).

## Verification performed in the development workspace

- Cross-built Windows HTTP/TLS and both CGI executables with llvm-mingw's
  GCC-compatible Clang driver, -std=c99 -Wall -Wextra -Werror.
- Linked TLS against MSYS2 UCRT64 OpenSSL 3.6.5.
- Portable CGI response parser test passed with address/undefined behavior
  sanitizers (leak detection disabled because the environment blocks it),
  plus a normal build and 10,000 malformed byte-buffer inputs.
- Existing Linux GCC build passed. Live HTTP and HTTPS/TLS static GET,
  CGI GET, binary POST with gzip, custom status/body, keep-alive, HEAD and
  shutdown passed.
- Native Windows preview 1 HTTP and TLS were verified by Fred on Windows.
  **Preview 2 native CGI HTTP/TLS smoke tests passed on Fred’s Windows PC**
  (symlink test skipped for lack of permission). Preview 3 and its HTTP
  rejection fix passed native Windows HTTP and HTTPS auth tests. Preview 4
  cross-builds cleanly; the new native Win32 file-operation suite must
  still be run on Windows (see UPLOAD.md).

## Next milestone

After native Windows file operations are verified, consider conditional atomic replacement,
quotas, and streaming/gzip without expanding the development listener’s exposure.
