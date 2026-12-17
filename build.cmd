@echo off
rem Builds gems-reborn with Visual Studio's compiler into build\ (or the
rem folder named as the first argument, e.g.  build.cmd build-seq).
setlocal
set VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat
if not exist "%VCVARS%" (
  echo build.cmd: Visual Studio C++ tools not found at "%VCVARS%"
  exit /b 1
)
call "%VCVARS%" >nul || exit /b 1
set OUT=%~1
if "%OUT%"=="" set OUT=build
cmake -S "%~dp0." -B "%~dp0%OUT%" -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%~dp0%OUT%" || exit /b 1
