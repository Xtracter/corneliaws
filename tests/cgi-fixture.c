/* A deliberately adversarial CGI test fixture. Never deploy this in www or
 * a real CGI directory; the smoke test copies it to a temporary directory. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#else
#include <unistd.h>
#endif

static const char *env(const char *name) {
    const char *value = getenv(name);
    return value ? value : "";
}

static int fill(unsigned int bytes) {
    char buffer[4096];
    memset(buffer, 'A', sizeof(buffer));
    while (bytes) {
        size_t n = bytes > sizeof(buffer) ? sizeof(buffer) : bytes;
        if (fwrite(buffer, 1, n, stdout) != n) return 1;
        bytes -= (unsigned int)n;
    }
    return 0;
}

static int echo(void) {
    unsigned char buffer[16384];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), stdin)) != 0)
        if (fwrite(buffer, 1, n, stdout) != n) return 1;
    return ferror(stdin) ? 1 : 0;
}

int main(void) {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 ||
        _setmode(_fileno(stdout), _O_BINARY) < 0) return 1;
#endif
    const char *q = env("QUERY_STRING");
    if (!strcmp(q, "echo") || !strcmp(q, "early")) {
        fputs("Content-Type: application/octet-stream\r\n\r\n", stdout);
        if (!strcmp(q, "early") && (fill(256*1024) || fflush(stdout))) return 1;
        return echo();
    }
    if (!strcmp(q, "headers")) {
        fputs("Status: 201 Created\nContent-Type: application/octet-stream\n"
              "Content-Length: 9999\nConnection: X-Ignore\nX-Ignore: remove\n"
              "Set-Cookie: a=1\nSet-Cookie: b=2\n\n", stdout);
        const unsigned char body[] = {0, 0x1a, 0xff, '\r', '\n'};
        return fwrite(body, 1, sizeof(body), stdout) == sizeof(body) ? 0 : 1;
    }
    if (!strcmp(q, "redirect")) {
        fputs("Location: /index.html\n\nredirect", stdout); return 0;
    }
    if (!strcmp(q, "empty")) {
        fputs("Status: 204 No Content\n\nignored", stdout); return 0;
    }
    if (!strcmp(q, "reset")) {
        fputs("Status: 205 Reset Content\n\nignored", stdout); return 0;
    }
    if (!strcmp(q, "malformed")) {
        fputs("this is not a header\r\n\r\nbody", stdout); return 0;
    }
    if (!strcmp(q, "transfer")) {
        fputs("Transfer-Encoding: chunked\r\n\r\n0\r\n\r\n", stdout); return 0;
    }
    if (!strcmp(q, "oversize")) {
        fputs("Content-Type: text/plain\n\n", stdout);
        return fill(9*1024*1024);
    }
    if (!strcmp(q, "timeout")) {
#ifdef _WIN32
        Sleep(20000);
#else
        sleep(20);
#endif
        fputs("Content-Type: text/plain\n\nToo late", stdout); return 0;
    }
    if (!strcmp(q, "exit")) {
        fputs("Content-Type: text/plain\n\nnot a successful response", stdout); return 3;
    }
    if (!strcmp(q, "ignore")) {
        fputs("Content-Type: text/plain\n\nignored input", stdout); return 0;
    }
    if (!strcmp(q, "stderr")) {
        fputs("Cornelia CGI fixture stderr marker\n", stderr);
        fputs("Content-Type: text/plain\n\nstdout only", stdout); return 0;
    }

    fputs("Content-Type: text/plain\r\n\r\n", stdout);
    const char *names[] = {"REQUEST_METHOD", "QUERY_STRING", "REQUEST_URI",
        "SCRIPT_NAME", "HTTP_X_TEST", "HTTP_COOKIE", "CONTENT_TYPE",
        "CONTENT_LENGTH", "REMOTE_ADDR", "SERVER_ADDR", "SERVER_NAME", "SERVER_PORT", "HTTPS",
        "HTTP_PROXY", "HTTP_AUTHORIZATION", "CORNY_TEST_SECRET", "REMOTE_USER", "AUTH_TYPE", NULL};
    for (int i = 0; names[i]; ++i) printf("%s=%s\n", names[i], env(names[i]));
    return 0;
}
