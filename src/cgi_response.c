/* Bounded CGI response parsing, independent of OS, sockets and TLS. */
#include "../include/cgi_response.h"
#include <string.h>

static int ascii_lower(unsigned char c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
}

static int equals_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i)
        if (!a[i] || !b[i] || ascii_lower((unsigned char)a[i]) !=
                             ascii_lower((unsigned char)b[i]))
            return 0;
    return 1;
}

static int equals(const char *a, const char *b) {
    size_t n = strlen(a);
    return n == strlen(b) && equals_n(a, b, n);
}

static int token_char(unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || (c && strchr("!#$%&'*+-.^_`|~", c));
}

static int hop_header(const char *name) {
    static const char *const blocked[] = {
        "Content-Length", "Connection", "Keep-Alive", "Proxy-Connection",
        "Transfer-Encoding", "TE", "Trailer", "Upgrade", "Server", "Date",
        "X-Content-Type-Options", NULL
    };
    for (size_t i = 0; blocked[i]; ++i)
        if (equals(name, blocked[i])) return 1;
    return 0;
}

static int named_token(const char *value, const char *name) {
    size_t name_len = strlen(name);
    while (*value) {
        while (*value == ' ' || *value == '\t' || *value == ',') ++value;
        const char *start = value;
        while (*value && *value != ',') ++value;
        const char *end = value;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) --end;
        if ((size_t)(end - start) == name_len && equals_n(start, name, name_len))
            return 1;
    }
    return 0;
}

int corny_cgi_parse(unsigned char *data, size_t length, corny_cgi_output *out) {
    memset(out, 0, sizeof(*out));
    size_t offset = 0, lines = 0;
    int complete = 0, location = 0, encoding = 0;
    while (offset < length && offset < CORNY_CGI_HEADER_LIMIT) {
        size_t start = offset;
        while (offset < length && offset < CORNY_CGI_HEADER_LIMIT &&
               data[offset] != '\n') {
            unsigned char c = data[offset];
            if (c == '\r') {
                if (offset+1 >= length || data[offset+1] != '\n') return -1;
            } else if ((c < 32 && c != '\t') || c == 127) return -1;
            if (offset - start >= CORNY_CGI_LINE_LIMIT) return -1;
            ++offset;
        }
        if (offset >= length || offset >= CORNY_CGI_HEADER_LIMIT) return -1;
        size_t end = offset++;
        if (end > start && data[end-1] == '\r') --end;
        data[end] = '\0';
        if (end == start) { complete = 1; break; }
        if (++lines > CORNY_CGI_MAX_HEADERS) return -1;

        char *name = (char *)data + start;
        char *value = strchr(name, ':');
        if (!value || value == name) return -1;
        *value++ = '\0';
        for (const char *p = name; *p; ++p)
            if (!token_char((unsigned char)*p)) return -1;
        while (*value == ' ' || *value == '\t') ++value;
        char *tail = value + strlen(value);
        while (tail > value && (tail[-1] == ' ' || tail[-1] == '\t'))
            *--tail = '\0';

        if (equals(name, "Status")) {
            if (out->status || strlen(value) < 3 || strlen(value) > 200 ||
                value[0] < '2' || value[0] > '5' ||
                value[1] < '0' || value[1] > '9' ||
                value[2] < '0' || value[2] > '9' ||
                (value[3] && value[3] != ' ')) return -1;
            out->code = 100*(value[0]-'0') + 10*(value[1]-'0') + value[2]-'0';
            out->status = value;
        } else {
            /* The server, never the child, controls HTTP framing. */
            if (equals(name, "Transfer-Encoding")) return -1;
            corny_cgi_field *f = &out->fields[out->count++];
            f->name = name;
            f->value = value;
            f->skip = hop_header(name);
        }
    }
    if (!complete) return -1;

    /* Strip headers nominated by the child's Connection field, but do not
       silently remove metadata needed to interpret the body's representation. */
    for (size_t i = 0; i < out->count; ++i) {
        corny_cgi_field *f = &out->fields[i];
        if (f->skip) continue;
        for (size_t j = 0; j < out->count; ++j) {
            if (equals(out->fields[j].name, "Connection") &&
                named_token(out->fields[j].value, f->name)) {
                if (equals(f->name, "Content-Type") ||
                    equals(f->name, "Content-Encoding") ||
                    equals(f->name, "Content-Range") ||
                    equals(f->name, "Location")) return -1;
                f->skip = 1;
            }
        }
        if (f->skip) continue;
        if (equals(f->name, "Content-Type")) {
            if (out->has_type++ || !*f->value) return -1;
        } else if (equals(f->name, "Content-Encoding")) {
            if (encoding++ || !*f->value) return -1;
        } else if (equals(f->name, "Location")) {
            if (location++ || !*f->value) return -1;
        }
    }
    if (!out->status) {
        out->code = location ? 302 : 200;
        out->status = location ? "302 Found" : "200 OK";
    }
    out->body = data + offset;
    out->body_len = length - offset;
    return 0;
}
