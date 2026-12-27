#ifndef CORNY_JSPZ_WIN_PATHS_H
#define CORNY_JSPZ_WIN_PATHS_H

#include <wchar.h>

#define CORNY_JSPZ_PATH_CAP 32768
#define CORNY_JSPZ_ENV_NAME "CORNY_JSPZ_JAVA"

/* Absolute existing java.exe, never a command or a PATH search by the OS. */
int corny_jspz_java_valid(const wchar_t *path);

/* Find an installed Java via the launcher's trusted JAVA_HOME or absolute
 * PATH entries. Returns 0 and an absolute java.exe path, or -1. */
int corny_jspz_default_java(wchar_t *out, size_t cap);

#endif
