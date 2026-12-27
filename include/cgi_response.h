#ifndef CORNELIA_CGI_RESPONSE_H
#define CORNELIA_CGI_RESPONSE_H

#include <stddef.h>

#define CORNY_CGI_HEADER_LIMIT 32768
#define CORNY_CGI_LINE_LIMIT 8192
#define CORNY_CGI_MAX_HEADERS 128

typedef struct {
    const char *name;
    const char *value;
    int skip;
} corny_cgi_field;

typedef struct {
    int code;
    const char *status;
    corny_cgi_field fields[CORNY_CGI_MAX_HEADERS];
    size_t count;
    const unsigned char *body;
    size_t body_len;
    int has_type;
} corny_cgi_output;

/* Parses an entire, bounded CGI stdout buffer in place. Its header area is
   modified (NUL delimiters); entity bytes remain completely untouched. */
int corny_cgi_parse(unsigned char *data, size_t length, corny_cgi_output *out);

#endif
