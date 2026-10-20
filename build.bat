@echo off
rem One-step build for Windows: needs only Docker Desktop (running).
rem Double-click it, or run "build.bat E:\" to also copy the result to the SD card in E:.
rem Everything lands in out\sd-card\. See README.md.
cd /d "%~dp0"
where docker >nul 2>nul || (echo Docker Desktop is needed: https://docs.docker.com/get-docker/ & pause & exit /b 1)
echo Preparing the build environment (the first time downloads about 1 GB)...
docker build -q -t opticraft-ds-builder . >nul || (echo Could not build the Docker image. Is Docker Desktop running? & pause & exit /b 1)
docker run --rm -v "%cd%:/work" -w /work -e MP -e MINECRAFT_DS opticraft-ds-builder sh tools/docker-build.sh || (pause & exit /b 1)
if not "%~1"=="" (xcopy /e /i /y "out\sd-card\*" "%~1\" >nul && echo Copied to %~1)
pause
