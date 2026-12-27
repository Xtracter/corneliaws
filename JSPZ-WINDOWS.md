# JSPZ on Windows

CorneliaWS already runs a small JSPZ engine on Linux: `src/jspz.c` translates
trusted JSP-style templates into Java and invokes Java through POSIX utilities.
That implementation uses Unix path separators, a Unix classpath, mkdir and
shell-based process invocation. It is not a native Windows CGI interpreter.

This optional Windows port uses a native `bin/jspz.exe` launcher and a
Java 21 renderer, `jspz/Jspz.java`. The latter runs through the JDK's
source-file launcher and compiles each trusted page in memory. It does not
replace Linux's existing JSPZ binary or change Cornelia's CGI server.

## Requirements

- 64-bit Windows 10/11, MSYS2 UCRT64 GCC for the native launcher.
- A full JDK 21 (not just a Java runtime) on the server machine.
- Cornelia's existing native Windows CGI implementation.

## Build

In MSYS2 UCRT64, from your repository directory:

    make -f makefile.windows jspz

The normal Windows `http` and `tls` build targets also compile the launcher.
No JDK is required to build the C server itself.

## Set the JDK

In Windows CMD, check your installation:

    echo %JAVA_HOME%
    "%JAVA_HOME%\bin\java.exe" -version

If JAVA_HOME points at your real JDK installation, create the local
configuration with:

    echo %JAVA_HOME%\bin\java.exe>conf\jspz-java.path

Otherwise create `conf/jspz-java.path` with a text editor. It must contain
one UTF-8 line, an absolute path to the actual JDK's java.exe. For example
(adjust to the installed path):

    C:\Program Files\Java\jdk-21\bin\java.exe

Do not surround the path with quotes. This local file is gitignored.
The launcher uses the configured executable directly, not a command shell
or PATH search. Cornelia's CGI environment does not inherit JAVA_HOME or
the caller's PATH, and no new variables are passed through to CGI.

## Enable the trusted interpreter mapping

Edit the existing `[cgi_exec_conf]` section of
`conf/corny-windows.conf` and add a single .jspz mapping with the absolute
path to your compiled native launcher. Example:

    .jspz=C:/Users/Admin/GIT/corneliaws/bin/jspz.exe

You may additionally enable the legacy .jsp extension:

    .jsp=C:/Users/Admin/GIT/corneliaws/bin/jspz.exe

Do not put quotes around the path; ordinary spaces in directory names
are supported. Do not duplicate the CGI configuration section. Keep
.cgi and .exe mappings and all other configuration unchanged.

The Windows CGI server executes trusted templates from the flat dedicated
`cgi-bin` directory. Do not move the engine or application templates into
the static www directory. A mapped JSPZ file in www remains forbidden;
we do not add a route that executes code from www. Restart the Windows
server after changing the mapping.

## Try it

From CMD, with the local JDK path configured, the launcher can run
a template directly:

    bin\jspz.exe cgi-bin\jspz-demo.jspz

Then start Cornelia HTTP:

    bin\cornelia-windows.cmd http

From a browser or another CMD window:

    curl.exe http://127.0.0.1:8080/cgi-bin/jspz-demo.jspz
    curl.exe --data-binary "Hello" http://127.0.0.1:8080/cgi-bin/jspz-demo.jspz

Use your existing trusted local certificate for HTTPS, as documented in
WINDOWS.md. Windows remains bound to loopback.

## Test

From CMD, with matching OpenSSL DLLs/CLI and the JDK available:

    py -3 tests\jspz-smoke.py
    py -3 tests\jspz-smoke.py --tls

Both tests use disposable homes and configuration. They do not modify
your real CGI mapping, local JDK-selection file, site, or certificate.
On Linux, `python3 tests/jspz-smoke.py` tests just the new portable Java
renderer with Java 21; the original Linux C launcher remains unchanged.
The Windows tests additionally check the native interpreter and CGI server.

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

Verification: portable renderer tested on Java 21/Linux against a fixture
with directives, declarations, UTF-8, escapes, raw parameters, binary body,
malformed Java, and the existing www/test.jspz source. The native C launcher
and Windows server execution still require the Windows build and tests.
