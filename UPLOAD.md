# CorneliaWS Preview 4 — Windows authenticated file store

**Experimental, localhost-only.** Builds on the verified Preview 3 plus
its HTTP rejection fix. The Linux code path and its existing write behavior
are unchanged. Do not expose this development listener to the Internet or
through a public reverse proxy.

## Install from CMD

Stop Cornelia with Ctrl+C. From Command Prompt:

```bat
cd /d C:\Users\Admin\GIT\corneliaws
git branch --show-current
git status
```

Check that you are on `windows-port`. Back up your local Windows config if
modified. Extract the Preview 4 ZIP over the checked-out Preview 3 with
the HTTP fix. Keep all existing passwords, certificates, keys, OpenSSL
3.6.5 DLLs, site files, CGI programs and tests. The ZIP is an overlay with
updated source/config/test files and two compiled x64 executables.

Both write methods are **disabled by default**. The temporary smoke test
turns them on for its own site, so test before enabling your real store:

```bat
py -3 tests\windows-upload-smoke.py
```

This test runs both HTTP and HTTPS and creates only temporary files,
passwords and certificates. It requires Python and OpenSSL CLI available
in PATH. Run in a Windows console so CTRL_BREAK_EVENT can stop the listener.
The system temporary directory must be on a local fixed NTFS volume.

## Enable the local store

Create a directory **next to** www and cgi-bin, not under either:

```bat
mkdir uploads
bin\mkpasswd.exe uploader > conf\uploads.passwd.new
```

Choose a new strong password and enter it twice, at least 15 printable ASCII
characters. If mkpasswd succeeds, replace the new store's password file:

```bat
move /Y conf\uploads.passwd.new conf\uploads.passwd
notepad conf\corny-windows.conf
```

In the existing [server_conf] section change these values:

```ini
server.allow.http.put=yes
server.allow.http.delete=yes
```

They are independent: leave one set to no if you do not need that method.
The new configuration contains the following separate realm. Merge it
into your existing config if you made local changes; preserve your other
realm names.

```ini
[auth_conf]
auth.realms=admin,rest,uploads
auth.admin.path=/admin
auth.admin.users=admin.passwd
auth.rest.path=/rest
auth.rest.users=admin.passwd
auth.uploads.path=/uploads
auth.uploads.users=uploads.passwd
[auth_conf]
```

The upload realm must match /uploads exactly. A parent/root realm is not
enough, and nested override realms are rejected for this store. Missing
or invalid credential records fail closed. Every user in uploads.passwd
can access the shared store; there is no per-user ownership or ACL.

Start the TLS listener:

```bat
bin\cornelia-windows.cmd tls
```

Use a second CMD window. Basic credentials are never challenged by this
store over plaintext HTTP. The other existing Windows routes retain their
Preview 3 behavior. Browser upload requests are not supported; use curl
or another API client with the explicit write-intent header. No CORS
headers are emitted.

## Try it manually

### Create a new file

```bat
echo Hello from Cornelia!>demo.txt
curl.exe --cacert cert\windows-cert.pem -i -u uploader -H "X-Cornelia-Write: 1" -H "Expect: 100-continue" -T demo.txt https://localhost:8443/uploads/demo.txt
```

curl prompts for the password. Expect 201 Created and Location.
For a regular file, curl sends a known Content-Length. The explicit
Expect header lets Cornelia reject bad auth, names, size, or existing
destinations before the client sends the body.

File data lands at `CORNELIA_HOME\uploads\demo.txt`. A second
PUT to the same name returns 409 Conflict. PUT is intentionally **create
only** in this first write preview; an explicit If-None-Match: * receives
412 Precondition Failed on an existing destination.

### Download the file

```bat
curl.exe --cacert cert\windows-cert.pem -u uploader --output downloaded-demo.txt https://localhost:8443/uploads/demo.txt
type downloaded-demo.txt
```

GET returns bytes with Content-Disposition: attachment and
application/octet-stream; HEAD returns the same length and no body.
There is no store listing or default page.

### Delete the file

```bat
curl.exe --cacert cert\windows-cert.pem -i -u uploader -H "X-Cornelia-Write: 1" -X DELETE https://localhost:8443/uploads/demo.txt
```

Expect 204 No Content, and 404 for a repeated deletion.
Delete requires correct credentials, explicit write intent and an enabled
DELETE flag. Confirm the file name before deleting.

## Limits and safety boundary

- The fixed store directory is CORNELIA_HOME/uploads, **outside both www
  and configured CGI roots**. The legacy www/uploads directory is not
  this API. Both roots must exist and not overlap when the store is present.
  Missing store with writes enabled, an unsafe/reparse store root, or
  missing exact /uploads realm with writes enabled prevents startup.
- Authenticated HTTPS only. All store requests are close-only, while
  static and CGI keep-alive remain unchanged. Auth and routing checks
  precede body reads; malformed HTTP or unauthorized requests never write.
- Flat, literal ASCII filenames up to 100 characters, exactly one dot.
  Supported suffixes: txt, csv, json, pdf, png, jpg, jpeg, zip, bin.
  No directories, traversal, percent decoding, alternate NTFS streams,
  device names, short-name aliases, hidden names, mapped CGI extensions,
  executable extensions, script extensions, or query strings.
- Every PUT requires exactly one valid Content-Length, including zero.
  Max size is the smaller of server.max_post_data (default 2 MiB)
  and the compile-time 8 MiB cap. Chunked transfer, partial PUT and
  content encoding are not supported. Requests rejected before the body
  is consumed close the connection; use Expect: 100-continue.
- Mutations need one exact X-Cornelia-Write: 1 header; Origin or
  Sec-Fetch-Site is rejected on mutations. The store is not a browser API.
  Supported write precondition: If-None-Match: * on PUT.
- Payload is completely read into bounded memory before any temporary
  file is created. The temporary file is generated with CNG randomness,
  written and flushed; Win32 FileRenameInfo with ReplaceIfExists=FALSE
  publishes it under the final name using an absolute canonical destination
  derived from the pinned directory (RootDirectory=NULL for Win32
  compatibility). Concurrent
  PUTs cannot intentionally replace the winning file. Crash recovery and
  power-loss durability are not claimed. A killed worker can leave an
  inaccessible .corny-upload-*.tmp file; an administrator may remove
  orphaned files while the server is stopped.
- The store root and CORNELIA_HOME are held by directory handles that
  disallow renaming/deletion during operations. GET and DELETE verify
  the opened file's normalized path, type, link count and attributes.
  Reparse points, hardlinks, hidden/system objects and non-files are
  rejected. DELETE uses FileDispositionInfo on that **same** open handle.
  NTFS is required. Trusted local administrators control the directories,
  configuration, ACLs and ancestry; this is not a sandbox against
  concurrent untrusted local filesystem mutation or an untrusted CGI process.
- Attachments use no-store and nosniff. File extensions are **not**
  content inspection or malware scanning. Do not execute unknown bytes.
- Successful mutations are recorded in the existing access log with
  username, filename and operation (no password). Win32 file-operation
  failures report their stage and native error code to stderr/error.log.
  This is ordinary
  operational logging, not an immutable audit trail. Do not commit logs.
- No per-user ownership, aggregate disk quota, malware scanner, resumable
  upload, rate limit, or public-facing protection. Limit trusted accounts,
  restrict local filesystem ACLs and keep this listener on 127.0.0.1.
  Do not run as Administrator. Remove unneeded files or disable writes.

## Validation

Windows builds: x64 HTTP and TLS compiled with C99 -Wall -Wextra -Werror
using llvm-mingw and the matching Preview 3 OpenSSL 3.6.5 libraries.
Linux GCC compiled and both existing HTTP/TLS authentication tests passed.

The new native Windows upload tests are provided but their execution must
be verified on a real Windows system. They check HTTP rejection, independent
write flags, authentication, browser-origin/intent checks, binary transfers,
empty files, HEAD, collision and preconditions, delete, strict framing,
size limit, traversal, hardlinks, optional symlinks/junctions, Expect,
concurrent create-only publication, truncated-body handling, and unsafe
configuration rejection. A symlink or junction test may skip if Windows
permissions do not permit creation.

After the new suite passes, run the Preview 3 regressions:

```bat
py -3 tests\auth-smoke.py
py -3 tests\auth-smoke.py --tls
py -3 tests\windows-smoke.py
py -3 tests\windows-smoke.py --tls
py -3 tests\windows-cgi-smoke.py
py -3 tests\windows-cgi-smoke.py --tls
```

Do not commit uploads/, local passwords, generated DLLs/exes, TLS keys,
logs, generated checksums or packages. The updated ignore rules retain
the prior password and log exclusions.

References:
- https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_rename_info
- https://learn.microsoft.com/en-us/windows/win32/api/winbase/ns-winbase-file_disposition_info
- https://cheatsheetseries.owasp.org/cheatsheets/File_Upload_Cheat_Sheet.html
