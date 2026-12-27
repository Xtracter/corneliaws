/* CorneliaWS native Windows CGI example.
 * Build: gcc -std=c99 -O2 hello-win.c -o hello-win.cgi
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static const char *env(const char *name) {
    const char *value = getenv(name);
    return value ? value : "";
}

int main(void) {
#ifdef _WIN32
    if (_setmode(_fileno(stdin), _O_BINARY) < 0 ||
        _setmode(_fileno(stdout), _O_BINARY) < 0) return 1;
#endif
    if (!strcmp(env("REQUEST_METHOD"), "POST")) {
        /* Echo binary request bytes exactly; no string operations on the body. */
        fputs("Content-Type: application/octet-stream\r\n\r\n", stdout);
        unsigned char buffer[4096];
        size_t count;
        while ((count = fread(buffer, 1, sizeof(buffer), stdin)) != 0)
            if (fwrite(buffer, 1, count, stdout) != count) return 1;
        return ferror(stdin) ? 1 : 0;
    }
    printf("Content-Type: text/plain; charset=utf-8\r\n\r\n");
    printf("Hello from native Cornelia CGI!\n"
           "REQUEST_METHOD=%s\nQUERY_STRING=%s\nHTTPS=%s\n"
           "SERVER_PORT=%s\nSCRIPT_NAME=%s\n",
           env("REQUEST_METHOD"), env("QUERY_STRING"), env("HTTPS"),
           env("SERVER_PORT"), env("SCRIPT_NAME"));
    return 0;
}
