@echo off
rem Windows surumunu derler ve baslatir. Hicbir guvenlik ayarini degistirmez.
rem Kullanim: run_windows.bat [--mock]
setlocal
cd /d "%~dp0"

if not defined MSYS2_ROOT set "MSYS2_ROOT=C:\msys64"
set "TOOLS=%MSYS2_ROOT%\ucrt64\bin"
set "BUILD=build\windows"

for %%T in (g++ cmake ninja) do if not exist "%TOOLS%\%%T.exe" (
    echo [HATA] %%T bulunamadi: "%TOOLS%"
    echo MSYS2 UCRT64 terminalinde su komutu calistir:
    echo   pacman -S --needed mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-gcc
    echo MSYS2 baska bir klasordeyse MSYS2_ROOT degiskenini o klasore ayarla.
    exit /b 1
)
set "PATH=%TOOLS%;%PATH%"

where git >nul 2>&1
if errorlevel 1 (
    echo [HATA] git bulunamadi. Raylib ve ImGui'yi indirmek icin gerekli.
    exit /b 1
)

ninja --version >nul 2>&1
if errorlevel 1 (
    echo [HATA] ninja calistirilamadi.
    goto :explain
)

cmake -S . -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 goto :build_failed
cmake --build "%BUILD%" --target OSProjectMotherboard
if errorlevel 1 goto :build_failed

"%BUILD%\OSProjectMotherboard.exe" %*
if not errorlevel 1 exit /b 0
echo [HATA] Uygulama baslatilamadi veya hatayla kapandi.
goto :explain

:build_failed
echo [HATA] Derleme tamamlanamadi. Ayrintilar yukarida.

:explain
rem Yalnizca okunur: 1 = Akilli Uygulama Denetimi acik
"%SystemRoot%\System32\reg.exe" query "HKLM\SYSTEM\CurrentControlSet\Control\CI\Policy" /v VerifiedAndReputablePolicyState 2>nul | "%SystemRoot%\System32\find.exe" "0x1" >nul
if errorlevel 1 exit /b 1
echo.
echo Akilli Uygulama Denetimi bu bilgisayarda acik. Imzasiz ninja.exe ve
echo OSProjectMotherboard.exe dosyalarini engelleyebilir.
echo   - Ayara dokunmadan kullanmak icin WSL surumu: run_wsl.bat
echo   - Kapatmayi dusunuyorsan once README'deki "Akilli Uygulama Denetimi"
echo     bolumunu oku. Karar senin; bu betik ayari degistirmez.
exit /b 1
