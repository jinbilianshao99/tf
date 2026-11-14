@echo off
setlocal

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"

set "VSPATH="
if exist "%VSWHERE%" (
  for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
)

if not defined VSPATH (
  echo [build] Visual Studio with C++ tools not found.
  exit /b 2
)

call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 2

pushd "%~dp0"

set "CMAKE_EXE=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
set "NINJA_EXE=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
where cmake >nul 2>nul && set "CMAKE_EXE=cmake"
where ninja >nul 2>nul && set "NINJA_EXE=ninja"

if exist "%NINJA_EXE%" (
  "%CMAKE_EXE%" -S . -B build -G Ninja -DCMAKE_MAKE_PROGRAM="%NINJA_EXE%" -DCMAKE_BUILD_TYPE=Release || goto :fail
) else (
  "%CMAKE_EXE%" -S . -B build -G "Visual Studio 17 2022" -A x64 || goto :fail
)

"%CMAKE_EXE%" --build build --config Release || goto :fail

set "BUILT="
if exist "build\Release\tf.exe" set "BUILT=build\Release\tf.exe"
if exist "build\tf.exe" set "BUILT=build\tf.exe"
if not defined BUILT (
  echo [build] tf.exe not produced.
  goto :fail
)

copy /y "%BUILT%" tf.exe >nul || goto :fail
echo [build] ok: %~dp0tf.exe
popd
endlocal
exit /b 0

:fail
popd
endlocal
exit /b 1
