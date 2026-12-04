@echo off
setlocal EnableExtensions EnableDelayedExpansion
set "MODE=%~1"
if "%MODE%"=="" set "MODE=quick"
if /I not "%MODE%"=="quick" if /I not "%MODE%"=="full" (
  echo Usage: tests\run_all_tests.bat [quick^|full]
  exit /b 2
)
pushd "%~dp0.."
set "BUILD_DIR=%CD%\out\build\windows-msvc-release"
if not exist "%BUILD_DIR%\CTestTestfile.cmake" (
  echo [test] CTest build directory not found. Run build.bat first.
  popd
  exit /b 2
)

set "CTEST_EXE=ctest"
where ctest >nul 2>nul
if errorlevel 1 (
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  if not exist "!VSWHERE!" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
  set "VSPATH="
  if exist "!VSWHERE!" (
    for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
  )
  if defined VSPATH set "CTEST_EXE=!VSPATH!\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"
)

if /I "%MODE%"=="full" (
  echo [test] Running quick and full CTest profiles...
  "%CTEST_EXE%" --test-dir "%BUILD_DIR%" -C Release --output-on-failure -L "quick|full"
) else (
  echo [test] Running quick CTest profile...
  "%CTEST_EXE%" --test-dir "%BUILD_DIR%" -C Release --output-on-failure -L quick
)
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" echo [test] FAILED with exit code %RC%.
if "%RC%"=="0" echo [test] ALL SELECTED TESTS PASSED.
popd
exit /b %RC%
