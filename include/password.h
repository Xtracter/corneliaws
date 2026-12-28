#ifndef CORNELIA_PASSWORD_H
#define CORNELIA_PASSWORD_H

#include <stddef.h>
#include <stdio.h>

#define CORNY_USER_MAX 63
#define CORNY_PASSWORD_MAX 256
#define CORNY_PASSWORD_MIN 15
#define CORNY_HASH_PREFIX "pbkdf2-sha256$600000$"
#define CORNY_HASH_LENGTH (sizeof(CORNY_HASH_PREFIX)-1+32+1+64)

int corny_username_valid(const char *user);
int corny_password_valid(const char *password);
int corny_password_hash(const char *password, char out[CORNY_HASH_LENGTH+1]);
/* 1 = match, 0 = wrong password, -1 = malformed hash or crypto error. */
int corny_password_check(const char *password, const char *hash);
/* All records must be well formed; duplicate users are rejected. */
int corny_password_file(const char *path, const char *user, const char *password);
/* Verify an already-open binary stream; caller retains ownership. */
int corny_password_stream(FILE *fd, const char *user, const char *password);
void corny_secret_clear(void *ptr, size_t size);
#endif
