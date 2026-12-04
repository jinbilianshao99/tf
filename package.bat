@echo off
setlocal EnableExtensions EnableDelayedExpansion
pushd "%~dp0"

call build.bat || goto :fail
call tests\run_all_tests.bat quick || goto :fail
where python >nul 2>nul || (echo [package] Python 3 is required for the source archive. & goto :fail)

set "BUILD_DIR=out\build\windows-msvc-release"
set "PACKAGES_DIR=out\packages"
if not exist "%PACKAGES_DIR%" mkdir "%PACKAGES_DIR%"

set "CPACK_EXE=cpack"
where cpack >nul 2>nul
if errorlevel 1 (
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  if not exist "!VSWHERE!" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
  set "VSPATH="
  if exist "!VSWHERE!" (
    for /f "usebackq tokens=*" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
  )
  if defined VSPATH set "CPACK_EXE=!VSPATH!\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cpack.exe"
)

"%CPACK_EXE%" --config "%BUILD_DIR%\CPackConfig.cmake" -C Release -B "%PACKAGES_DIR%" || goto :fail
python scripts\package_source.py --output "%PACKAGES_DIR%\tf-1.5.0-source.zip" || goto :fail

echo [package] generated packages in %~dp0%PACKAGES_DIR%
popd
endlocal
exit /b 0

:fail
popd
endlocal
exit /b 1
