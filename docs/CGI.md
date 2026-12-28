# CGI

Cornelia supports CGI programs. Linux retains its established streaming
CGI path (including gzip); Windows uses a bounded, buffered native CGI
implementation. Trust all code and interpreters you install: CGI runs as
the server account, not inside a security sandbox.

## Linux configuration

The historical Linux interpreter mappings in `conf/corny.conf` are:

```ini
[cgi_exec_conf]
.cgi=[shell]
.pl=[shell]
.py=[shell]
.php=/usr/bin/php-cgi
.jgazm=jgazm/jgazm
.jsp=bin/jspz
.jspz=bin/jspz
[cgi_exec_conf]
```

Adjust mappings to installed interpreters. For PHP CGI on Ubuntu:
`sudo apt install php-cgi`. See [JSPZ](JSPZ.md) for Java templates.
The legacy Linux CGI implementation requires further filesystem and
deployment safety review.

## Windows configuration

Use the separate, flat `cgi-bin/` directory, outside the static document
root. In `conf/corny-windows.conf`:

```ini
[server_conf]
server.cgi-bin=cgi-bin
server.max_post_data=2097152
[server_conf]

[cgi_exec_conf]
.cgi=[native]
.exe=[native]
.jspz=[jspz]
# .php=C:/php/php-cgi.exe
# .py=C:/Python313/python.exe
[cgi_exec_conf]
```

Merge these entries into the existing sections; do not replace unrelated
settings. Use absolute interpreter paths without quotes or arguments
(paths with spaces are supported). Do not use [shell] on Windows.
A native Windows CGI must be a Windows PE binary, not a Linux ELF binary.
Mapped CGI extensions are not served from the static document root.
Removing the CGI mappings disables CGI.

Build a sample in MSYS2 UCRT64:

```sh
gcc -std=c99 -O2 cgi-bin/hello-win.c -o cgi-bin/hello-win.cgi
```

Try it with the HTTP server running:

```bat
curl.exe "http://127.0.0.1:8080/cgi-bin/hello-win.cgi?name=Fredrik"
curl.exe -H "Content-Type: text/plain" --data-binary "Hello from Fredrik" http://127.0.0.1:8080/cgi-bin/hello-win.cgi
```

Write CGI headers, a blank line and the response body to stdout.
Use binary stdin/stdout (_setmode in C) for arbitrary bytes on Windows.
CGI programs handle their own POST data and application behavior.

## CGI environment

Common documented variables include CONTENT_LENGTH, CONTENT_TYPE,
QUERY_STRING, REQUEST_METHOD, REQUEST_URI, SCRIPT_FILENAME and SCRIPT_NAME.
Linux also documents REDIRECT_STATUS and SERVER_NAME. Windows provides
SERVER_PORT and HTTPS. Incoming headers are exposed as HTTP_ variables
(with exclusions); authenticated CGI receives REMOTE_USER and AUTH_TYPE.

Authorization and Proxy-Authorization are not forwarded. Windows also
omits HTTP_PROXY and hop-by-hop fields, rejects ambiguous mapped headers
and constructs a clean environment rather than inheriting the server's.
See [authentication](AUTH.md) for realm behavior.

## Windows limits and troubleshooting

Windows validates buffered output before transmitting it: 8 MiB total
output, 2 MiB maximum CGI request body (or lower configured limit),
15-second execution deadline and an eight-process CGI tree limit.
Failures or invalid output produce 502; timeouts produce 504; oversized
POSTs produce 413. HEAD, Status, Location, Content-Type and multiple
Set-Cookie fields are supported. Cornelia controls response framing;
CGI Transfer-Encoding is rejected. No Windows CGI gzip or chunked
request-body decoding. The server supports bounded Expect: 100-continue.

Only trusted CGI and interpreters may be installed. Keep scripts outside
www and ensure untrusted users cannot write to CGI directories or
configuration. Basic auth does not supply application authorization or
CSRF protection. Browser-origin requests to local CGI are possible even
without CORS.

For build/test commands, process isolation and logs, see [WINDOWS.md](WINDOWS.md).
