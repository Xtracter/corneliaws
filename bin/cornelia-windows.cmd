@echo off
setlocal

if /I "%~1"=="-h" goto help
if /I "%~1"=="--help" goto help

pushd "%~dp0.." || exit /b 1
set "CORNELIA_HOME=%CD%"

if "%~1"=="" goto http
if /I "%~1"=="http" goto http
if /I "%~1"=="tls" goto tls

echo Invalid server mode: %~1
call :help
popd
exit /b 1

:http
"%CORNELIA_HOME%\bin\cornelia_d.exe" -http
goto done

:tls
"%CORNELIA_HOME%\bin\cornelia_tls.exe" -tls

:done
set "RESULT=%ERRORLEVEL%"
popd
exit /b %RESULT%

:help
call :usage
echo.
echo Server command-line options:
echo.

if exist "%~dp0cornelia_tls.exe" (
    "%~dp0cornelia_tls.exe" --help
) else (
    "%~dp0cornelia_d.exe" --help
)

exit /b %ERRORLEVEL%
:usage
echo Cornelia Web Server - Windows
echo.
echo Usage: %~nx0 [http^|tls^|-h^|--help]
echo.
echo   http       Start HTTP server (default)
echo   tls        Start HTTPS/TLS server
echo   -h         Display help
echo   --help     Display help
echo.
echo Press Ctrl+C to stop the server.
exit /b 0