# CorneliaWS — maintenance update 1

Base: windows-port, 76842362f313e9e759b723058a4227b4129a9799.

This is a focused source-only maintenance change, not a feature release.
It leaves the native Windows listener, CGI, upload store, and TLS configuration
unchanged. No certificates, passwords, site files, DLLs or executables are
included.

Changes:
- Use the existing filename/host strings directly for MIME and virtual-host
  lookup instead of copying into fixed-size temporary arrays. MIME selection
  uses the final filename extension. The existing JavaScript override and
  fallback content type are preserved.
- Check the result of stat() before examining its output.
- Replace Linux directory listing with an owned, growing HTML buffer capped
  at 1 MiB. Escape displayed names and link attributes; list directories first,
  skip symbolic links/special entries, and emit absolute links from the URL.
  Names outside the current URL parser's supported syntax are displayed as
  text. A listing that exceeds the cap returns an error rather than a partial
  page. HEAD sends matching Content-Length without a body.
- Add a Linux HTTP/TLS functional regression test.

Apply the distributed patch from the root of your checkout:
  git apply --check <path-to-patch>
  git apply <path-to-patch>

Linux:
  make webs misc
  gcc -std=c99 tests/cgi-fixture.c -o tests/cgi-fixture.cgi
  python3 tests/linux-maintenance-smoke.py
  python3 tests/linux-maintenance-smoke.py --tls
  python3 tests/auth-smoke.py
  python3 tests/auth-smoke.py --tls

Windows (MSYS2 UCRT64; execute the Python tests on Windows):
  make -f makefile.windows http tls cgi-demo cgi-test
  py -3 tests/windows-smoke.py
  py -3 tests/windows-smoke.py --tls
  py -3 tests/windows-cgi-smoke.py --tls
  py -3 tests/auth-smoke.py --tls

The Linux normal and instrumented static/directory suites and both existing
Linux authentication suites passed during development. Native Windows builds
and execution have not been verified for this patch. Leak detection was
disabled in the instrumented build run; this is not a leak certification.

Still to do: broaden resource-lifecycle checks, bound Linux worker admission,
review response/framing paths, and audit the remaining legacy modules before
considering public deployment. This is not a complete production-readiness
review. Retain the Windows preview's loopback-only boundary.
