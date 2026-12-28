# FTP / FTPS (Linux)

Cornelia includes an experimental FTP/FTPS server. It is not implemented
on Windows and is not suitable for public deployment.

Users are defined in `conf/ftp.passwd` and have read/write access.
Optional anonymous access is read-only. Disable anonymous access unless
specifically needed. Use the same PBKDF2 password records as HTTP;
regenerate legacy DES records using [mkpasswd](AUTH.md).
Do not send credentials using cleartext FTP.

## Local testing

An example using implicit FTP over TLS:

```sh
bin/ftp_cornelia -bind 127.0.0.1 -port 8821 -ftps
```

Use a trusted local certificate/key. The documented implementation shares
the default Cornelia web server certificate configuration. The
`-anonymous_allowed` option enables anonymous access when required.

For passive-mode connections, Cornelia attempts to determine its IP;
`bin/findip` can help diagnose that address. Spaces in filenames are
replaced by underscores.

Documented commands: USER, PASS, STAT, NOOP, QUIT, SYST, PORT, LIST, PWD,
CWD, RETR, TYPE, PASV, STOR, MKD, RNFR, RNTO, DELE.

The shared password migration and Linux build are documented, but
FTP/FTPS runtime interoperability and public-use security have not been
verified in the integration review.
