#define _POSIX_C_SOURCE 200809L
#include "../include/password.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <conio.h>
#include <io.h>
#else
#include <unistd.h>
#include <termios.h>
#include <sys/stat.h>
#endif

static int read_line(char *password, int interactive) {
    size_t n = 0;
    int c, overflow = 0;
#ifdef _WIN32
    while ((c = interactive ? _getch() : getchar()) != EOF && c != '\n' && c != '\r') {
        if (interactive && (c == 0 || c == 224)) { (void)_getch(); overflow = 1; continue; }
        if (interactive && c == 3) return -1;
        if (interactive && c == 8) { if (n) --n; continue; }
#else
    (void)interactive;
    while ((c = getchar()) != EOF && c != '\n') {
#endif
        if (!c || n >= CORNY_PASSWORD_MAX) overflow = 1;
        else password[n++] = (char)c;
    }
#ifdef _WIN32
    if (!interactive && c == '\r' && getchar() != '\n') return -1;
#endif
    password[n] = 0;
    return overflow || c == EOF ? -1 : 0;
}

int main(int argc, char **argv) {
    int batch = argc == 3 && !strcmp(argv[1], "--stdin");
    const char *user = batch ? argv[2] : argc == 2 ? argv[1] : "";
    if (!corny_username_valid(user)) {
        fprintf(stderr, "Usage: mkpasswd [--stdin] username\n");
        return 1;
    }
    char password[CORNY_PASSWORD_MAX+1] = {0}, verify[CORNY_PASSWORD_MAX+1] = {0};
    char hash[CORNY_HASH_LENGTH+1] = {0};
    int result = 1;
#ifndef _WIN32
    struct termios old, hidden;
    if (!batch) {
        if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &old)) {
            fprintf(stderr, "A terminal is required (or use --stdin for automation).\n");
            goto done;
        }
        hidden = old;
        hidden.c_lflag &= (tcflag_t)~(ECHO | ISIG);
        if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &hidden)) goto done;
    }
#else
    if (!batch && !_isatty(_fileno(stdin))) {
        fprintf(stderr, "A console is required (or use --stdin for automation).\n");
        goto done;
    }
#endif
    if (!batch) fprintf(stderr, "Password (15-256 printable ASCII characters): ");
    int bad = read_line(password, !batch);
    if (!batch) fprintf(stderr, "\nRepeat password: ");
    bad |= read_line(verify, !batch);
#ifndef _WIN32
    if (!batch && tcsetattr(STDIN_FILENO, TCSANOW, &old)) bad = -1;
#endif
    if (!batch) fprintf(stderr, "\n");
    if (bad || strcmp(password, verify) || corny_password_hash(password, hash)) {
        fprintf(stderr, "Password rejected (mismatch, invalid length/characters, or crypto failure).\n");
        goto done;
    }
    if (printf("%s:%s\n", user, hash) >= 0 && fflush(stdout) == 0) result = 0;
done:
    corny_secret_clear(password, sizeof(password));
    corny_secret_clear(verify, sizeof(verify));
    corny_secret_clear(hash, sizeof(hash));
    return result;
}
