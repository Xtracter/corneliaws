/* Portable tests of the exact buffered response parser used on Windows. */
#include "../include/cgi_response.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static void expect_bad(const char *value) {
    size_t n = strlen(value);
    unsigned char *copy = malloc(n+1); assert(copy);
    memcpy(copy, value, n+1);
    corny_cgi_output result;
    assert(corny_cgi_parse(copy, n, &result) != 0);
    free(copy);
}

int main(void) {
    corny_cgi_output o;
    unsigned char data[] = "Status: 201 Created\r\nContent-Type: application/octet-stream\r\n"
        "Content-Length: 4\r\nSet-Cookie: a=1\r\nSet-Cookie: b=2\r\n"
        "Connection: X-Ignore\r\nX-Ignore: remove\r\n\r\n\0\x01\xff\r\n";
    assert(!corny_cgi_parse(data, sizeof(data)-1, &o));
    assert(o.code == 201 && !strcmp(o.status, "201 Created") && o.has_type == 1);
    assert(o.body_len == 5 && !memcmp(o.body, "\0\x01\xff\r\n", 5));
    assert(o.count == 6);
    assert(o.fields[1].skip && !o.fields[2].skip && !o.fields[3].skip &&
           o.fields[4].skip && o.fields[5].skip);

    unsigned char redirect[] = "Location: /index.html\n\n";
    assert(!corny_cgi_parse(redirect, sizeof(redirect)-1, &o));
    assert(o.code == 302 && o.body_len == 0);
    unsigned char noentity[] = "Status: 204 No Content\n\nignored";
    assert(!corny_cgi_parse(noentity, sizeof(noentity)-1, &o) && o.code == 204);
    unsigned char empty[] = "Content-Type: text/plain\r\n\r\n";
    assert(!corny_cgi_parse(empty, sizeof(empty)-1, &o) && !o.body_len);

    expect_bad("Content-Type: text/plain\r\n");
    expect_bad("Malformed\r\n\r\nhello");
    expect_bad("Bad Header: value\n\n");
    expect_bad("Status: 100 Continue\n\n");
    expect_bad("Status: 999 invalid\n\n");
    expect_bad("Status: 200 OK\nStatus: 201 Created\n\n");
    expect_bad("Status: 200OK\n\n");
    expect_bad("Content-Type: text/plain\nContent-Type: text/html\n\n");
    expect_bad("Content-Type: text/plain\nConnection: Content-Type\n\n");
    expect_bad("Location: /a\nLocation: /b\n\n");
    expect_bad("Transfer-Encoding: chunked\n\n0\r\n\r\n");
    expect_bad("Content-Type: text/plain\rBad: yes\n\n");
    expect_bad("Content-Type: \x01\n\n");

    unsigned char nul[] = "X-Test: a\0b\n\n";
    assert(corny_cgi_parse(nul, sizeof(nul)-1, &o));
    unsigned char longline[CORNY_CGI_LINE_LIMIT+100];
    memset(longline, 'x', sizeof(longline));
    assert(corny_cgi_parse(longline, sizeof(longline), &o));

    /* Exercise arbitrary malformed input with deterministic pseudo-random bytes. */
    unsigned int random = 17;
    unsigned char fuzz[4096];
    for (unsigned int i = 0; i < 10000; ++i) {
        random = random*1664525u+1013904223u;
        size_t len = random % sizeof(fuzz);
        for (size_t j = 0; j < len; ++j) {
            random = random*1664525u+1013904223u;
            fuzz[j] = (unsigned char)(random >> 24);
        }
        corny_cgi_parse(fuzz, len, &o);
    }
    puts("PASS: CGI response parser, binary body, framing, status, filters, malformed headers");
    return 0;
}
