# HTTP authentication

Both platforms use the same PBKDF2 password format. Regenerate all legacy
DES records before using protected routes. Both platforms require TLS
for protected requests from non-loopback TCP peers.

## Create or migrate a password file (Windows CMD)

Run from the installation directory. Back up existing credentials securely
before replacing them. Do not put credentials in the repository.

Create the new password file interactively, using a fresh temporary file:

```bat
bin\mkpasswd.exe admin > conf\admin.passwd.new
```

Enter a new password twice (input is hidden; choose at least 15 printable
ASCII characters). **Only after the command succeeds**:

```bat
move /Y conf\admin.passwd.new conf\admin.passwd
```

For multiple users, generate a separate fresh record and append it to the
new file before replacing the old one; duplicate usernames fail closed.
Use unique passwords, and do not enter passwords on a command line.
The redirection writes only the salted hash record. If generation fails,
do not replace your working file. In scripts, `mkpasswd --stdin username`
reads two newline-terminated matching passwords from stdin; never put the
password in arguments or scripts.

The same account file is used by /admin and /rest in the default Windows
configuration. If the file contains any old DES record, bad record, duplicate
user, or unsupported algorithm, the entire file is rejected. Missing files
and incorrect credentials give 401 for a configured realm.

Start TLS:

```bat
bin\cornelia-windows.cmd tls
```

Open https://localhost:8443/admin/ in your browser. The browser should prompt
for username and password. Use your trusted local certificate. You can also
use curl from another CMD window without putting the password in arguments:

```bat
curl.exe --cacert cert\windows-cert.pem -i https://localhost:8443/admin/
curl.exe --cacert cert\windows-cert.pem -i -u admin https://localhost:8443/admin/
```

The first request should return 401 with WWW-Authenticate; the second prompts
for the password and returns 200 if it is correct and www/admin/index.html
exists. The Windows build does not execute PHP from www/rest; such content
still needs to be moved to the dedicated CGI directory and explicitly mapped.

HTTP is available for localhost development (`bin\cornelia-windows.cmd http`).
Basic authentication sends reversible Base64 credentials, not encrypted
credentials. Cornelia refuses protected HTTP requests from non-loopback
clients; use TLS for any credential use beyond localhost. Do not expose the Windows
listener through a reverse proxy or public listener.

## Realm configuration

```ini
[auth_conf]
auth.realms=admin,rest,tools
auth.admin.path=/admin
auth.admin.users=admin.passwd
auth.rest.path=/rest
auth.rest.users=admin.passwd
auth.tools.path=/cgi-bin/hello-win.cgi
auth.tools.users=admin.passwd
[auth_conf]
```

Add the tools realm only if you wish to authenticate the CGI demo. All users
from the selected file have access to that realm. Paths match on component
boundaries: /admin protects /admin and descendants, but not /administer.
Nested realms use the longest matching path. Windows matching ignores ASCII
case, Linux uses case-sensitive paths. A canonical alias or default page
cannot silently switch to a different protected realm. /admin and /rest
remain forbidden on Windows when they lack a configured matching realm.
Authentication happens before Windows CGI body acceptance or 100 Continue.

Realm names: 1–63 ASCII letters, numbers, underscores, dots or hyphens.
Use literal absolute URL paths (no dot traversal or percent encoding).

### Password file locations

Use either a traditional filename or an explicit installation-relative path.
Both Linux and Windows understand both slash styles (forward slashes are
recommended for portable configuration).

| Value of `auth.<realm>.users` | File beneath `CORNELIA_HOME` |
| --- | --- |
| `admin.passwd` | `conf/admin.passwd` (legacy behavior) |
| `conf/admin.passwd` | `conf/admin.passwd` |
| `security/team/admin.passwd` | `security/team/admin.passwd` |
| `security\team\admin.passwd` | `security/team/admin.passwd` |
| `./admin.passwd` | `admin.passwd` in the installation root |

There is no fallback search. Use the explicit `./` prefix to select a
file directly in the home root rather than in `conf/`. Paths have a maximum of 127 ASCII
characters and must end in lowercase `.passwd`. Components may use letters,
digits, underscores, hyphens and dots, but may not start or end with a dot.
Absolute, drive-relative and UNC paths, empty components, traversal (`..`),
internal `.` components, Windows device names and alternate streams are
rejected at configuration time. A malformed realm section rejects
configuration; Linux config reload retains the previous config on error.

Password files must be ordinary, single-link files. Symbolic links and
Windows reparse points (including junctions) below the home root are refused,
including links pointing inside the installation. Missing, inaccessible or
unsafe files fail closed with 401. The verifier reads from the checked open
file without reopening its pathname. On Linux, directory-relative opens
reject symlinks; Windows pins directories during lookup and checks the
opened path. No new runtime dependencies are required.

**Keep passwords outside all web, CGI, alias and upload roots.** The home
boundary is not a guarantee of confidentiality for files placed in a
servable or writable directory. Keep the installation root, its ancestors,
credential files and their parent directories under trusted administrator
control; arbitrary concurrent local filesystem mutation is not a supported
security boundary. Do not use inline credentials.

For authenticated CGI, the server provides REMOTE_USER and AUTH_TYPE=Basic.
Authorization and Proxy-Authorization are not forwarded into CGI or Linux
proxy requests and are redacted in diagnostic header dumps. Every protected
request is authenticated independently, even on a reused connection. The
server adds no-store for its protected static/CGI responses. Restrict
application actions using authorization and CSRF protection: Basic auth alone
does not sandbox CGI or protect state-changing application requests.

## Password format and build

Format: `username:pbkdf2-sha256$600000$<32 hex salt>$<64 hex derived key>`.

- PBKDF2-HMAC-SHA256, 600,000 iterations, random 128-bit salt, 256-bit result.
- Windows uses system CNG (bcrypt.dll), including HTTP builds without OpenSSL.
- Linux uses OpenSSL libcrypto, including the no-TLS build. Both verify the
  same format; no fallback to DES. Usernames are case-sensitive. Passwords
  are 15–256 printable ASCII bytes; colons/spaces are allowed.
- File bounds: 256 users, 64 KiB, strict lowercase hex, blank lines and
  comments starting with # allowed, CRLF and LF supported.
- The verifier uses a fixed work factor and a comparison with no early exit.
  This implementation does not provide rate-limiting or account lockout. Stay local.

Both platforms: `make all cgi-test` (HTTP and TLS), or `make http cgi-test` (HTTP only).

Linux migration: the new mkpasswd CLI also creates records for conf/ftp.passwd.
Use the same interactive procedure, replacing the old file only on success:

```sh
umask 077
bin/mkpasswd admin > conf/admin.passwd.new && mv conf/admin.passwd.new conf/admin.passwd
```
 If using the experimental Linux FTP/FTPS
server, regenerate its password file too (it now uses this shared verifier).
FTP runtime interoperability is not yet tested and public FTP remains unsuitable.
Authenticating protected Linux routes occurs before directory handling, with
symlink/hardlink aliases refused when any realm exists. Legacy Linux file IO
is path-based, so untrusted concurrent local filesystem mutation is not
supported. Protected Linux proxy/endpoint routes are not dispatched as such
by the documented implementation; do not rely on virtual-host or endpoint
mappings to enforce isolation. Linux URL paths containing percent encoding are rejected.

## Regression tests and repository hygiene

Run `auth-smoke.py` over HTTP and TLS as described in the
[README](../README.md) and [Windows test instructions](WINDOWS.md).
The suite checks password generation, random salts, challenges, invalid
credentials, HEAD, duplicate headers, realm boundaries and overlaps,
aliases, keep-alive, CGI username, binary POST and rejection of missing,
legacy or malformed files. It also checks both relative path styles, explicit
root paths, traversal and Windows device/stream rejection, outside file
symlinks, directory symlinks/junctions, hardlinks and nonregular files.
Windows file symlink tests may skip without permission; the junction test
must pass.

Check that password files and private keys are untracked. If any were
previously tracked, back up and rotate the credentials/keys, then use
`git rm --cached -- <exact tracked path>` to remove that entry from Git
without deleting the local copy. Never reuse published passwords or keys;
removing them from the current revision does not erase Git history.
Do not commit password files, TLS private keys or logs.

References:
- https://cheatsheetseries.owasp.org/cheatsheets/Password_Storage_Cheat_Sheet.html
- https://learn.microsoft.com/en-us/windows/win32/api/bcrypt/nf-bcrypt-bcryptderivekeypbkdf2
- https://docs.openssl.org/master/man3/PKCS5_PBKDF2_HMAC/
