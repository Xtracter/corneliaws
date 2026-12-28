@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Native Windows GCC-only build. No Make, MSYS2 shell, or Java required.
rem Keep compiler inputs and targets in sync with makefile.windows.
pushd "%~dp0" || exit /b 1

set "TARGET=%~1"
if not defined TARGET set "TARGET=default"
if /i "%TARGET%"=="help" goto usage_ok
if "%TARGET%"=="/?" goto usage_ok
if not "%~2"=="" goto usage
if /i "%TARGET%"=="clean" goto clean
if /i not "%TARGET%"=="default" if /i not "%TARGET%"=="test" if /i not "%TARGET%"=="cgi-parser-test" if /i not "%TARGET%"=="all" if /i not "%TARGET%"=="http" if /i not "%TARGET%"=="tls" if /i not "%TARGET%"=="cgi-demo" if /i not "%TARGET%"=="cgi-test" if /i not "%TARGET%"=="mkpasswd" if /i not "%TARGET%"=="jspz" goto usage

if not defined CC set "CC=gcc"
if not defined CFLAGS set "CFLAGS=-O3 -Wall -Wextra"
if not defined OPENSSL_LIBS set "OPENSSL_LIBS=-lssl -lcrypto"
"%CC%" --version >nul 2>&1
if errorlevel 1 (
    echo GCC not found. Put a 64-bit MinGW-w64 GCC on PATH or set CC to its executable path. 1>&2
    goto fail
)
if not exist "bin\." mkdir bin
if not exist "bin\." goto fail

set "SOURCES=src/webs.c src/base64.c src/conf.c src/misc.c src/platform_win.c src/windows_static.c src/windows_upload.c src/windows_cgi.c src/jspz_win_paths.c src/cgi_response.c src/password.c src/http_auth.c"
set "WINFLAGS=-std=c99 -D_WIN32_WINNT=0x0601"
if /i "%TARGET%"=="default" goto default
if /i "%TARGET%"=="all" goto all
if /i "%TARGET%"=="test" goto test
if /i "%TARGET%"=="cgi-parser-test" goto parser_only
if /i "%TARGET%"=="http" goto http
if /i "%TARGET%"=="tls" goto tls
if /i "%TARGET%"=="cgi-demo" goto demo_only
if /i "%TARGET%"=="cgi-test" goto test_only
if /i "%TARGET%"=="mkpasswd" goto passwd_only
if /i "%TARGET%"=="jspz" goto jspz_only
goto usage

:all
call :compile_tls
if errorlevel 1 goto fail
:default
call :compile_http
if errorlevel 1 goto fail
call :compile_passwd
if errorlevel 1 goto fail
call :compile_jspz
if errorlevel 1 goto fail
call :compile_demo
if errorlevel 1 goto fail
if /i "%TARGET%"=="test" goto run_tests
goto success

:test
goto all

:run_tests
call :compile_test
if errorlevel 1 goto fail
call :compile_parser
if errorlevel 1 goto fail
if not defined PYTHON set "PYTHON=py -3"
%PYTHON% tests/run-regression.py
if errorlevel 1 goto fail
goto success

:parser_only
call :compile_parser
if errorlevel 1 goto fail
goto success

:http
call :compile_http
if errorlevel 1 goto fail
call :compile_passwd
if errorlevel 1 goto fail
call :compile_jspz
if errorlevel 1 goto fail
goto success

:tls
call :compile_tls
if errorlevel 1 goto fail
call :compile_passwd
if errorlevel 1 goto fail
call :compile_jspz
if errorlevel 1 goto fail
goto success

:demo_only
call :compile_demo
if errorlevel 1 goto fail
goto success

:test_only
call :compile_test
if errorlevel 1 goto fail
goto success

:passwd_only
call :compile_passwd
if errorlevel 1 goto fail
goto success

:jspz_only
call :compile_jspz
if errorlevel 1 goto fail
goto success

:compile_http
echo Building bin/cornelia_d.exe...
"%CC%" %WINFLAGS% -DNO_SSL %CPPFLAGS% %CFLAGS% %SOURCES% -o bin/cornelia_d.exe %LDFLAGS% -lws2_32 -lbcrypt
exit /b %errorlevel%

:compile_tls
echo Building bin/cornelia_tls.exe...
if defined OPENSSL_DIR goto tls_sdk
"%CC%" %WINFLAGS% %CPPFLAGS% %OPENSSL_CPPFLAGS% %CFLAGS% %SOURCES% -o bin/cornelia_tls.exe %LDFLAGS% %OPENSSL_LDFLAGS% %OPENSSL_LIBS% -lws2_32 -lbcrypt
exit /b %errorlevel%
:tls_sdk
"%CC%" %WINFLAGS% %CPPFLAGS% %OPENSSL_CPPFLAGS% -I"%OPENSSL_DIR%/include" %CFLAGS% %SOURCES% -o bin/cornelia_tls.exe %LDFLAGS% %OPENSSL_LDFLAGS% -L"%OPENSSL_DIR%/lib" %OPENSSL_LIBS% -lws2_32 -lbcrypt
exit /b %errorlevel%

:compile_passwd
echo Building bin/mkpasswd.exe...
"%CC%" %WINFLAGS% %CPPFLAGS% %CFLAGS% src/mkpasswd.c src/password.c -o bin/mkpasswd.exe %LDFLAGS% -lbcrypt
exit /b %errorlevel%

:compile_jspz
echo Building bin/jspz.exe...
"%CC%" %WINFLAGS% -municode %CPPFLAGS% %CFLAGS% src/jspz_win.c src/jspz_win_paths.c -o bin/jspz.exe %LDFLAGS%
exit /b %errorlevel%

:compile_demo
echo Building cgi-bin/hello-win.cgi...
"%CC%" -std=c99 %CPPFLAGS% %CFLAGS% cgi-bin/hello-win.c -o cgi-bin/hello-win.cgi %LDFLAGS%
exit /b %errorlevel%

:compile_test
echo Building tests/cgi-fixture.cgi...
"%CC%" -std=c99 %CPPFLAGS% %CFLAGS% tests/cgi-fixture.c -o tests/cgi-fixture.cgi %LDFLAGS%
exit /b %errorlevel%

:compile_parser
"%CC%" -std=c99 -Wall -Wextra -Werror -O2 src/cgi_response.c tests/cgi-response-test.c -o tests/cgi-response-test.exe
if errorlevel 1 exit /b 1
tests\cgi-response-test.exe
exit /b %errorlevel%

:clean
for %%F in (bin\jspz.exe bin\mkpasswd.exe bin\cornelia_d.exe bin\cornelia_tls.exe cgi-bin\hello-win.cgi tests\cgi-fixture.cgi tests\cgi-response-test.exe) do (
    if exist "%%F" (
        del /q "%%F"
        if exist "%%F" goto fail
    )
)
goto success

:usage
echo Usage: build.cmd [default^|all^|http^|tls^|cgi-demo^|cgi-test^|cgi-parser-test^|mkpasswd^|jspz^|test^|clean^|help] 1>&2
goto fail

:usage_ok
echo Usage: build.cmd [default^|all^|http^|tls^|cgi-demo^|cgi-test^|cgi-parser-test^|mkpasswd^|jspz^|test^|clean^|help]
echo Default: HTTP, password tool, JSPZ launcher, CGI demo
echo all: also build TLS; test: build all and run core tests
echo For TLS, set OPENSSL_DIR to a matching MinGW-w64 OpenSSL SDK if needed.
popd
exit /b 0

:success
echo Cornelia build: %TARGET% OK.
popd
exit /b 0

:fail
echo Cornelia build failed. 1>&2
popd
exit /b 1
