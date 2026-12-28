# JSPZ — a lightweight JSP-style Java engine

JSPZ translates trusted JSP-style templates into Java without a servlet
container. It is optional; the ordinary C server does not require Java.

## Linux (original engine)

The native C launcher uses `java` and `javac` and caches generated classes
based on modification times. A full JDK is required. Override the tools
or working directory if needed:

```sh
export JSPZ_JAVA=my_custom_java
export JSPZ_JAVAC=my_custom_javac
export JSPZ_WORKDIR=myworkdir
bin/jspz myjspz.jspz
```

The default working directory is ./JSPZWD, where user JARs can be installed.
The original engine recognizes .jsp and .jspz, with interpreter mappings
described in [CGI.md](CGI.md).

Supported syntax includes page import and contentType directives,
expressions, scriptlets and declarations. The original engine includes a
static import of java.lang.System.*. JSP action tags (such as jsp:useBean)
are not supported.

```jsp
<%@ page contentType="text/html" %>
<html>
  <body>
    <%=request.getParameter("name")%>
  </body>
</html>
```

The request object exposes getParameter(String), getContentType(),
getQueryString(), getRequestMethod(), getContentLength(), and getPostData()
(returning byte[]).

The Windows implementation uses a separate native launcher and Java 21
renderer at jspz/Jspz.java, not the Linux shell-based launcher.

## Windows requirements

- 64-bit Windows 10/11, MinGW-w64 GCC for the native launcher (MSYS2 optional).
- A full JDK 21 (not just a Java runtime) on the server machine.
- Cornelia's existing native Windows CGI implementation.

## Windows build

From your repository directory:

    make jspz

Or, in native Windows CMD without Make:

    build.cmd jspz

The normal Windows `http` and `tls` build targets also compile the launcher.
No JDK is required to build the C server itself.

## Get started: no Java configuration file required

Install a full JDK 21 (or compatible newer JDK). Cornelia discovers Java in
this order:

1. Optional local `conf/jspz-java.path` override.
2. `%JAVA_HOME%\bin\java.exe`.
3. `java.exe` in the absolute directories on the server's PATH.

Check from Windows CMD:

    java -version
    echo %JAVA_HOME%

If Java is not on PATH, set JAVA_HOME to the JDK directory (not its bin
directory or the executable itself), for example:

    set "JAVA_HOME=C:\Program Files\Java\jdk-21"

The change applies to the CMD session and its child processes. Restart
Cornelia from that session after changing the environment.

You can optionally create `conf/jspz-java.path` with a text editor. It must
contain a single UTF-8 line specifying the absolute path to the actual
JDK's java.exe. For example:

    C:\Program Files\Java\jdk-21\bin\java.exe

A surrounding pair of quotes is accepted, but is not necessary. This file
is gitignored and Windows-only. If it exists but is invalid, JSPZ fails
rather than silently using a different installation. Remove the file to
restore automatic discovery. Cornelia can start and serve normal content
without Java; only JSPZ requests require a JDK.

Java is launched directly without a shell. The Windows CGI server forwards
only the selected Java executable to JSPZ, not the server's full PATH or
other environment variables. Relative and empty PATH entries are ignored.

## Default interpreter mapping

The shipped `conf/corny-windows.conf` includes the following mapping:

    .jspz=[jspz]

It resolves to `bin/jspz.exe` under the Cornelia installation. No absolute
repository path is needed. The legacy absolute interpreter mapping remains
supported if you have a custom installation. Optionally add
`.jsp=[jspz]` in the same `[cgi_exec_conf]` section to enable .jsp files.

The Windows CGI server executes trusted templates from the flat dedicated
`cgi-bin` directory. Do not move the engine or application templates into
the static www directory. A mapped JSPZ file in www remains forbidden;
we do not add a route that executes code from www. Restart the Windows
server after changing the mapping.

## Try it

From CMD, with a JDK installed and discoverable, the launcher can run
a template directly:

    bin\jspz.exe cgi-bin\jspz-demo.jspz

Then start Cornelia HTTP:

    bin\cornelia-windows.cmd http

From a browser or another CMD window:

    curl.exe http://127.0.0.1:8080/cgi-bin/jspz-demo.jspz
    curl.exe --data-binary "Hello" http://127.0.0.1:8080/cgi-bin/jspz-demo.jspz

Use your existing trusted local certificate for HTTPS, as documented in
[WINDOWS.md](WINDOWS.md). Windows binds to loopback by default; see the
README for the optional bind-address setting.

## Regression tests

From CMD, with matching OpenSSL DLLs/CLI and the JDK available:

    py -3 tests\jspz-smoke.py
    py -3 tests\jspz-smoke.py --tls

Both tests use disposable homes and configuration. They do not modify
your real CGI mapping, local JDK-selection file, site, or certificate.
On Linux, `python3 tests/jspz-smoke.py` tests just the new portable Java
renderer with Java 21; the original Linux C launcher remains unchanged.
The Windows tests additionally check automatic discovery via JAVA_HOME and
PATH, the optional override, and installation-relative CGI mapping over
HTTP and TLS.

## Compatibility and security limits

Supported: page import and contentType directives, Java expressions,
scriptlets, declarations, JSP comments, literal UTF-8 HTML, and the original
JspzHttpRequest methods (raw query parameters, request metadata, binary POST
data). Additional trusted JARs/ZIPs can be installed in CORNELIA_HOME/JSPZWD.
For standalone Java execution JSPZ_WORKDIR can override this directory;
the Windows CGI environment does not forward arbitrary environment settings.
For standalone tests the renderer can be invoked directly with the
configured JDK: `java jspz/Jspz.java cgi-bin/jspz-demo.jspz`.

The renderer compiles each request in memory instead of using the legacy
Linux mtime cache. Compilation failures go to stderr and return nonzero,
so Cornelia sends a 502, not Java source or a successful CGI response.
The existing CGI 15-second timeout and output/POST/process limits remain.
A large Java application or slow cold start can exceed that timeout.

JSPZ is for trusted administrator-written Java code, not user-uploaded
templates. Java code executes as the user's server account; the CGI job
enforces resource/lifecycle boundaries, not a Java security sandbox.
Do not enable write access to the CGI directory or JDK selection file for
untrusted users. The feature is local-development only.
