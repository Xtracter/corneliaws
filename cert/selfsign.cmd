@echo off
REM
REM This will create a self signed certificate for localhost and 127.0.0.1
REM
REM

openssl req -x509 -newkey rsa:2048 -sha256 -nodes -days 365 -keyout windows-key.pem -out windows-cert.pem -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"