#ifndef CORNELIA_PLATFORM_H
#define CORNELIA_PLATFORM_H

/* Socket handles are pointer-sized on Win64, not CRT file descriptors. */
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET corny_socket;
#else
typedef int corny_socket;
#endif

#endif
