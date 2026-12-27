# Preview 4: Windows connection-close fix

Install on top of Preview 4 and its PUT publication fix. Stop Cornelia before replacing the binaries.
No configuration, certificate, password, or upload-store changes are included.

For a completed HTTP or TLS handler, the Windows worker now half-closes the TCP send side (after TLS close_notify when applicable) and discards residual raw transport bytes, bounded to 250 ms and 64 KiB. It does not interpret discarded bytes as further requests or allow rejected bodies to reach a handler. Oversized or slow rejected bodies may still be interrupted.

The static smoke test now checks the full rejection response for POST, PUT, GET with bodies (2 bytes and 32 KiB), and a POST with Expect: 100-continue whose body has not been sent. The static and CGI suites use real HTTP(S) readiness probes.

Both x64 Windows executables were cross-compiled with -Wall -Wextra -Werror. Python test syntax was checked. Native Windows runtime verification is pending.

Run from the repository root in CMD:

    py -3 tests\windows-smoke.py --tls
    py -3 tests\windows-smoke.py
    py -3 tests\windows-cgi-smoke.py --tls
    py -3 tests\windows-cgi-smoke.py
    py -3 tests\auth-smoke.py --tls
    py -3 tests\auth-smoke.py
    py -3 tests\windows-upload-smoke.py

The symbolic-link coverage still depends on Windows symlink permission. Do not commit the fix until regression tests pass.
