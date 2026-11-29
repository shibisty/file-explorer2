@echo off
rem Build Explorer 2.0 with Qt 6 + MinGW (paths match the Qt Online Installer layout).
setlocal
if "%QTDIR%"=="" set QTDIR=C:\Qt\6.11.1\mingw_64
set PATH=%QTDIR%\bin;C:\Qt\Tools\mingw1310_64\bin;C:\Qt\Tools\CMake_64\bin;C:\Qt\Tools\Ninja;%PATH%
cd /d "%~dp0"

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QTDIR%" || exit /b 1
cmake --build build || exit /b 1

if not exist dist mkdir dist
copy /y build\explorer2.exe dist\ >nul
copy /y build\WebView2Loader.dll dist\ >nul
rem DLLs for SFTP (libssh2 + OpenSSL), copied by CMake next to the exe
for %%f in (build\libssh2*.dll build\libcrypto-3-x64.dll build\libssl-3-x64.dll build\zlib1.dll) do if exist "%%f" copy /y "%%f" dist\ >nul
windeployqt --release --no-system-d3d-compiler --no-opengl-sw dist\explorer2.exe || exit /b 1
echo.
echo Done: %~dp0dist\explorer2.exe
