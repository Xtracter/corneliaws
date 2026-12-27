@echo off
setlocal
pushd "%~dp0.." || exit /b 1
set "CORNELIA_HOME=%CD%"
if "%~1"=="" goto http
if /I "%~1"=="http" goto http
if /I "%~1"=="tls" goto tls
echo Usage: %~nx0 [http^|tls]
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
