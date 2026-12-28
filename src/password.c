#include "../include/password.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifdef _WIN32
#include "../include/platform.h"
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>
#endif

#define ITERATIONS 600000
#define MAX_USERS 256
#define SALT_BYTES 16
#define KEY_BYTES 32

void corny_secret_clear(void *ptr, size_t size) {
#ifdef _WIN32
    SecureZeroMemory(ptr, size);
#else
    OPENSSL_cleanse(ptr, size);
#endif
}

int corny_username_valid(const char *user) {
    size_t n = strlen(user);
    if (!n || n > CORNY_USER_MAX) return 0;
    for (; *user; ++user)
        if (!((*user >= 'a' && *user <= 'z') || (*user >= 'A' && *user <= 'Z') ||
              (*user >= '0' && *user <= '9') || *user == '_' || *user == '-' ||
              *user == '.')) return 0;
    return 1;
}

int corny_password_valid(const char *password) {
    size_t n = strlen(password);
    if (n < CORNY_PASSWORD_MIN || n > CORNY_PASSWORD_MAX) return 0;
    /* Printable ASCII; identical byte interpretation on both platforms. */
    for (; *password; ++password)
        if ((unsigned char)*password < 32 || (unsigned char)*password > 126) return 0;
    return 1;
}

static int derive(const char *password, const unsigned char *salt, unsigned char *key) {
#ifdef _WIN32
    BCRYPT_ALG_HANDLE alg = NULL;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL,
                                    BCRYPT_ALG_HANDLE_HMAC_FLAG) != 0) return -1;
    NTSTATUS result = BCryptDeriveKeyPBKDF2(alg, (PUCHAR)password,
        (ULONG)strlen(password), (PUCHAR)salt, SALT_BYTES, ITERATIONS, key, KEY_BYTES, 0);
    BCryptCloseAlgorithmProvider(alg, 0);
    return result == 0 ? 0 : -1;
#else
    return PKCS5_PBKDF2_HMAC(password, (int)strlen(password), salt, SALT_BYTES,
                            ITERATIONS, EVP_sha256(), KEY_BYTES, key) == 1 ? 0 : -1;
#endif
}

static void hex(char *out, const unsigned char *in, size_t count) {
    const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < count; ++i) {
        out[i*2] = digits[in[i] >> 4];
        out[i*2+1] = digits[in[i] & 15];
    }
    out[count*2] = 0;
}

static int unhex(char c) {
    if (c >= '0' && c <= '9') return c-'0';
    if (c >= 'a' && c <= 'f') return c-'a'+10;
    return -1;
}

static int decode_hex(const char *in, unsigned char *out, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        int a = unhex(in[2*i]), b = unhex(in[2*i+1]);
        if (a < 0 || b < 0) return -1;
        out[i] = (unsigned char)(a*16+b);
    }
    return 0;
}

static int parse_hash(const char *hash, unsigned char *salt, unsigned char *key) {
    const size_t prefix = sizeof(CORNY_HASH_PREFIX)-1;
    return strlen(hash) != CORNY_HASH_LENGTH ||
           strncmp(hash, CORNY_HASH_PREFIX, prefix) ||
           hash[prefix+32] != '$' ||
           decode_hex(hash+prefix, salt, SALT_BYTES) ||
           decode_hex(hash+prefix+33, key, KEY_BYTES) ? -1 : 0;
}

int corny_password_hash(const char *password, char out[CORNY_HASH_LENGTH+1]) {
    unsigned char salt[SALT_BYTES], key[KEY_BYTES];
    if (!corny_password_valid(password)) return -1;
#ifdef _WIN32
    if (BCryptGenRandom(NULL, salt, sizeof(salt), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
        return -1;
#else
    if (RAND_bytes(salt, sizeof(salt)) != 1) return -1;
#endif
    int result = derive(password, salt, key);
    if (!result) {
        size_t prefix = sizeof(CORNY_HASH_PREFIX)-1;
        memcpy(out, CORNY_HASH_PREFIX, prefix);
        hex(out+prefix, salt, sizeof(salt));
        out[prefix+32] = '$';
        hex(out+prefix+33, key, sizeof(key));
    }
    corny_secret_clear(key, sizeof(key));
    return result;
}

int corny_password_check(const char *password, const char *hash) {
    unsigned char salt[SALT_BYTES], expected[KEY_BYTES], actual[KEY_BYTES];
    int result = -1;
    if (corny_password_valid(password) && !parse_hash(hash, salt, expected) &&
        !derive(password, salt, actual)) {
        volatile unsigned char diff = 0;
        for (size_t i = 0; i < sizeof(actual); ++i) diff |= actual[i] ^ expected[i];
        result = diff == 0;
    }
    corny_secret_clear(expected, sizeof(expected));
    corny_secret_clear(actual, sizeof(actual));
    return result;
}

int corny_password_file(const char *path, const char *user, const char *password) {
    if (!corny_username_valid(user) || !corny_password_valid(password)) return 0;
    FILE *fd = fopen(path, "rb");
    if (!fd) return -1;
    int result = corny_password_stream(fd, user, password);
    fclose(fd);
    return result;
}

int corny_password_stream(FILE *fd, const char *user, const char *password) {
    if (!corny_username_valid(user) || !corny_password_valid(password)) return 0;
    char line[512], selected[CORNY_HASH_LENGTH+1] = {0};
    char (*users)[CORNY_USER_MAX+1] = calloc(MAX_USERS, sizeof(*users));
    int result = -1, count = 0;
    size_t total = 0;
    if (!users) goto done;
    for (;;) {
        size_t n = 0;
        int c;
        while ((c = fgetc(fd)) != EOF && c != '\n') {
            if (++total > 65536 || !c || n >= sizeof(line)-1) goto done;
            line[n++] = (char)c;
        }
        if (++total > 65536 || ferror(fd)) goto done;
        if (c == EOF && n == 0) break;
        if (n && line[n-1] == '\r') --n;
        line[n] = 0;
        if (!n || line[0] == '#') continue;
        char *colon = strchr(line, ':');
        unsigned char salt[SALT_BYTES], key[KEY_BYTES];
        if (!colon || count >= MAX_USERS) goto done;
        *colon++ = 0;
        if (!corny_username_valid(line) || parse_hash(colon, salt, key)) {
            corny_secret_clear(key, sizeof(key));
            goto done;
        }
        corny_secret_clear(key, sizeof(key));
        for (int i = 0; i < count; ++i) if (!strcmp(users[i], line)) goto done;
        strcpy(users[count++], line);
        if (!strcmp(user, line)) strcpy(selected, colon);
    }
    if (selected[0]) result = corny_password_check(password, selected);
    else {
        /* Same KDF for an unknown account; never authorize the dummy match. */
        static const char dummy[] = CORNY_HASH_PREFIX
            "00000000000000000000000000000000$"
            "0000000000000000000000000000000000000000000000000000000000000000";
        (void)corny_password_check(password, dummy);
        result = 0;
    }
done:
    corny_secret_clear(selected, sizeof(selected));
    corny_secret_clear(line, sizeof(line));
    free(users);
    return result;
}
