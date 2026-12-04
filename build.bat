@echo off
setlocal EnableExtensions
pushd "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VSPATH="
if exist "%VSWHERE%" (
  for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
)
if not defined VSPATH (
  echo [build] Visual Studio 2022 C++ tools were not found.
  goto :fail
)

call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 goto :fail

set "CMAKE_EXE=cmake"
where cmake >nul 2>nul
if errorlevel 1 (
  set "CMAKE_EXE=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
)
if not exist "%CMAKE_EXE%" if not "%CMAKE_EXE%"=="cmake" (
  echo [build] CMake was not found in Visual Studio.
  goto :fail
)

"%CMAKE_EXE%" --preset windows-msvc-release || goto :fail
"%CMAKE_EXE%" --build --preset windows-msvc-release --parallel || goto :fail

set "BUILT=out\build\windows-msvc-release\Release\tf.exe"
if not exist "%BUILT%" (
  echo [build] expected output not found: %BUILT%
  goto :fail
)
copy /y "%BUILT%" tf.exe >nul || goto :fail
echo [build] success: %~dp0tf.exe
popd
endlocal
exit /b 0

:fail
popd
endlocal
exit /b 1
