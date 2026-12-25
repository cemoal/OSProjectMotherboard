@echo off
rem Builds and starts the app in WSL's default distribution. Set MB_DISTRO to use another one.
rem Options go to the app: run_wsl.bat --mock=amd
setlocal
cd /d "%~dp0"
if defined MB_DISTRO (
    wsl -d "%MB_DISTRO%" --cd "%CD%" -- bash ./run_wsl.sh %*
) else (
    wsl --cd "%CD%" -- bash ./run_wsl.sh %*
)
