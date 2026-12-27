#ifndef CORNELIA_HTTP_AUTH_H
#define CORNELIA_HTTP_AUTH_H
#include "webs.h"

int corny_auth_path_valid(const char *path);
int corny_auth_file_valid(const char *file);
int corny_auth_prefix(const char *path, const char *prefix);
const auth_conf *corny_auth_realm(const server_conf *conf, const char *path);
/* Authenticate before dispatch; returns 0=allowed, 1=response already sent. */
int corny_auth_request(http_request *req, const server_conf *conf, const char *path);
/* Canonical paths must not switch to a different protected realm. */
int corny_auth_canonical(const http_request *req, const server_conf *conf,
                         const char *path);
#endif
