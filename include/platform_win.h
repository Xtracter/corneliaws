#ifndef CORNELIA_PLATFORM_WIN_H
#define CORNELIA_PLATFORM_WIN_H
#ifdef _WIN32
#include "webs.h"
#include <stdint.h>

int corny_windows_main(int argc, char **argv);
int corny_win_recv(corny_socket s, char *buffer, int len);
int corny_win_send(corny_socket s, const char *buffer, int len);
int corny_win_timeout(corny_socket s, long microseconds);
int corny_win_parse_target(const char *target, http_request *request);
/* Shared Windows routing helpers. */
#define CORNY_WIN_CGI_MAX_INPUT (2U * 1024U * 1024U)
int corny_win_cgi_route(const http_request *request, const server_conf *conf);
int corny_win_cgi_config(const server_conf *conf);
int corny_win_cgi_extension(const server_conf *conf, const char *filename);
int corny_win_send_headers(http_request *request, const char *status,
                          const char *type, uint64_t size, int cgi);
void corny_win_status_response(http_request *request, const char *status, int cgi);
void corny_win_cgi_response(http_request *request, const server_conf *conf);
void corny_win_static_response(http_request *request, const server_conf *conf);
int corny_win_upload_route(const http_request *request);
int corny_win_upload_gate(const http_request *request, const server_conf *conf);
int corny_win_upload_config(const server_conf *conf);
void corny_win_upload_response(http_request *request, const server_conf *conf,
                               int length_headers, unsigned long body_len);

#endif
#endif
