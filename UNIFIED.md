# CorneliaWS: unified-platform — integration checkpoint 1

Base: Linux branch commit 79b9e47, as supplied in cornelia-linux.zip.
Windows source: the supplied snapshot of origin/windows-port
(cornelia-windows.zip). The exact Windows HEAD commit was not supplied.

This checkpoint integrates the tested Windows preview into the maintained
Linux tree. It is an initial shared-source baseline, not a complete platform
refactoring or a production security certification.

## Apply to your existing integration branch

In Windows CMD, from C:\Users\Admin\GIT\cornelia-unified:

    git status --short --branch
    git log -1 --oneline
    git -c core.whitespace=cr-at-eol apply --check --index ..\cornelia-unified-phase1.patch
    git -c core.whitespace=cr-at-eol apply --index ..\cornelia-unified-phase1.patch

The branch should start at 79b9e47 with a clean index and working tree.
The patch does not touch the site, existing Linux startup scripts, bundled
libraries, or local certificate/password contents. It does not merge branch
history: it integrates the source snapshots. Keep the two original branches.

After backing up any local credential/key files, remove their repository
entries while keeping the files on disk:

    git rm --cached -- conf/admin.passwd conf/ftp.passwd cert/.passwd cert/mykey.key

The Linux snapshot contains those tracked files. The patch deliberately
omits their contents and therefore cannot untrack them itself. Do not copy
them to another installation or reuse their credentials. Generate a fresh
private key/certificate and new account passwords; any previous committed
secrets remain in Git history, so untracking alone does not make them safe.
If those keys/credentials ever protected a real service, rotate/revoke them
as appropriate. The public certificate file is not a private key.

## What is shared?

- src/webs.c: common HTTP parsing, headers, request framing, keep-alive,
  error handling, socket transport calls, request authentication and routing.
- src/conf.c: configuration loader (platform-specific validation where needed).
- src/password.c, src/http_auth.c: one password format and realm implementation;
  Linux uses libcrypto, Windows uses the system CNG library.
- include/platform.h: portable socket type; platform_win.h exposes Windows
  helpers. Windows platform-specific listener/process/static/CGI/store code is
  in platform_win.c, windows_static.c, windows_cgi.c and windows_upload.c.
- src/cgi_response.c: portable buffered CGI parser used by Windows.
  Linux retains its established streaming CGI implementation.
- makefile selects makefile.linux or makefile.windows.

Several POSIX-specific functions still reside in webs.c behind conditional
compilation. Extracting those into a more complete Linux platform layer is
the next refactoring step after the native Windows build and tests pass.
Moving files now would make it harder to verify integration regressions.

## What is preserved?

Linux maintenance: shell script LF attributes, original build_all,
linux-smoke.py, 404 for missing paths, 403 for disabled directory listing,
existing CGI/static/proxy/virtual-host handling, HTTP/TLS, FTP tools.
The Windows branch's safe bounded directory listing, MIME and virtual-host
lookup improvements and additional tests are brought into Linux.

Windows: Winsock/Win32 native worker processes, HTTP/TLS, static files,
strict authentication, native and explicitly mapped CGI, isolated HTTPS
upload store, keep-alive, and all existing Windows tests. The listener
remains loopback-only.

## Build and test Linux (Ubuntu)

    sudo apt install build-essential libssl-dev zlib1g-dev python3 openssl
    ./build_all
    make cgi-test cgi-parser-test
    python3 tests/linux-smoke.py
    python3 tests/linux-smoke.py --tls
    python3 tests/linux-maintenance-smoke.py
    python3 tests/linux-maintenance-smoke.py --tls
    python3 tests/auth-smoke.py
    python3 tests/auth-smoke.py --tls

HTTP-only web server:

    make nossl
    python3 tests/linux-smoke.py
    python3 tests/auth-smoke.py

The HTTP-only web build still needs libcrypto for PBKDF2; make nossl also
builds the legacy FTP tools. Before testing TLS again run make webs.
Do not install bundled libraries into /usr/lib; existing project startup
scripts and test harnesses supply their local library path. The historical
installation docs are not instructions to replace system libraries.

## Build and test Windows (MSYS2 UCRT64)

Install GCC, make and matching OpenSSL (UCRT64), if not already done:

    pacman -S --needed make mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-openssl

From the checkout in an MSYS2 UCRT64 terminal:

    make -f makefile.windows -B http tls cgi-demo cgi-test

Or select the platform via the root makefile:

    make PLATFORM=windows -B http tls cgi-demo cgi-test

Do not use the generated Linux CGI fixture on Windows. The -B recompiles
it natively. Ensure the corresponding OpenSSL DLLs are available on PATH
or beside bin/cornelia_tls.exe (use the actual DLL names in your UCRT64
installation, not the DLLs for a different version).

In native Windows CMD, with Python and openssl.exe on PATH (for example
set PATH=C:\msys64\ucrt64\bin;%PATH% if MSYS2 was installed there):

    py -3 tests\windows-smoke.py
    py -3 tests\windows-smoke.py --tls
    py -3 tests\windows-cgi-smoke.py
    py -3 tests\windows-cgi-smoke.py --tls
    py -3 tests\auth-smoke.py
    py -3 tests\auth-smoke.py --tls
    py -3 tests\windows-upload-smoke.py

Tests use temporary servers, certificates, and credentials. Do not start
your real server for the tests. Symlink tests may skip if Windows lacks
the required permission.

After passing tests, start your development server with:

    bin\cornelia-windows.cmd http
    bin\cornelia-windows.cmd tls

For actual TLS startup you need your own local cert/key as documented in
WINDOWS.md. For protected URLs regenerate account records. On Windows CMD:

    bin\mkpasswd.exe admin > conf\admin.passwd.new

Check the exit code before replacing the old file; after successful
generation only:

    move /Y conf\admin.passwd.new conf\admin.passwd

Linux equivalent (restrict permissions):

    umask 077
    bin/mkpasswd admin > conf/admin.passwd.new && mv conf/admin.passwd.new conf/admin.passwd

Passwords are 15–256 printable ASCII bytes. Old DES records no longer
authenticate. If FTP is used, regenerate conf/ftp.passwd too. Windows
already-generated PBKDF2 records are compatible.

## Feature differences and limitations

Both implementations remain native; no emulation or large portability
framework is introduced.

| Feature | Linux | Windows |
| --- | --- | --- |
| HTTP, TLS, Basic auth, keep-alive | Yes | Yes |
| Static content | Yes | Yes |
| CGI | Existing streaming implementation | Explicitly mapped native/interpreter CGI |
| Directory listing, virtual hosts, proxy, custom endpoints | Existing Linux implementation | Not implemented |
| FTP/FTPS | Existing Linux implementation | Not implemented |
| JSPZ tool | Existing Linux C launcher | Optional native launcher + Java renderer (see JSPZ-WINDOWS.md) |
| PUT/DELETE | Existing legacy REST implementation | New isolated HTTPS-only store; disabled by default |
| Listener | Existing Linux behavior | Loopback only |

Do not treat these as equivalent security guarantees. Linux's existing
configuration enables legacy PUT/DELETE; turn these off for development
or external exposure pending a separate review (set both
server.allow.http.put and server.allow.http.delete to no). The new Windows
store has not been ported to Linux. Linux URL parsing now rejects percent
encoding, dot components and malformed paths; protected requests require
TLS outside loopback and authentication file format changes apply to Linux
as well. Application-specific legacy routing, FTP/FTPS runtime behavior,
resource limits, CGI filesystem safety, and public deployment need further
testing/review. See AUTH.md, UPLOAD.md and WINDOWS.md for details; their
older preview branch/install instructions are historical.

## Verification of the supplied integration

- Linux GCC build of web server, mkpasswd, FTP and utility targets: PASS.
- Linux HTTP and TLS: original static/HEAD/403/404/keep-alive smoke: PASS.
- Linux HTTP and TLS: extended files/MIME/virtual-host/listing smoke: PASS.
- Shared auth suite on Linux HTTP and TLS: PASS, including CGI and aliases.
- Linux no-TLS web build, HTTP static and auth smoke: PASS.
- Portable Windows CGI response-parser unit test on Linux: PASS.
- Native Windows binaries and runtime: PENDING (no native or MinGW Windows
  compiler/runtime in the integration environment).
- FTP/FTPS runtime, proxy integration, and public deployment: NOT VERIFIED.

The no-TLS build emits unused-parameter warnings in two legacy proxy
helpers; they are not build failures.

After your Windows tests pass, review the staged changes and untracked
credential status. Do not merge to master yet. Next steps: commit this
checkpoint on unified-platform, verify on your Linux machine, add dual-OS
CI, then extract the remaining platform-specific code incrementally.
