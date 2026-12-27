# Preview 3 HTTP rejection fix

Stop Cornelia, then extract over the working Preview 3 checkout.
Replace the four files at their existing paths. Passwords, config,
certificate, private key, OpenSSL DLLs, and CGI fixtures are unchanged.

Run in CMD:
    py -3 tests\auth-smoke.py
    py -3 tests\auth-smoke.py --tls

Fix: consume bounded HTTP headers before returning a 400 for an invalid
request line or target. The target still cannot reach auth or routing.
Validate full response framing for GET/HEAD and a reused connection.
Readiness now uses a real HTTP(S) request instead of a bare TCP connect.
Build: Windows x64 HTTP and TLS compiled with -Werror. Updated auth
smoke tests passed on Linux HTTP and TLS. Native Windows retest pending.
