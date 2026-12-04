@echo off
setlocal
set MODE=%~1
if "%MODE%"=="" set MODE=quick
rem this script lives in tests\, so work from the parent directory
pushd "%~dp0.."

echo ================================================
echo  tf test suite  (%MODE%)
echo ================================================
echo.

echo [1/6] regression (byte-exact behaviour)
powershell -NoProfile -ExecutionPolicy Bypass -File tests\run_tests.ps1
if errorlevel 1 goto :fail
echo.

echo [2/6] M1 safety regressions
powershell -NoProfile -ExecutionPolicy Bypass -File tests\m1_regression.ps1
if errorlevel 1 goto :fail
echo.

echo [3/6] M2 boundary and CLI regressions
powershell -NoProfile -ExecutionPolicy Bypass -File tests\m2_regression.ps1
if errorlevel 1 goto :fail
echo.

echo [4/6] documentation accuracy (claims in the manual)
powershell -NoProfile -ExecutionPolicy Bypass -File tests\docs_tests.ps1
if errorlevel 1 goto :fail
echo.

if "%MODE%"=="full" (
  echo [5/6] deep tests ^(1 GB fixture: scale, memory, concurrency^)
  powershell -NoProfile -ExecutionPolicy Bypass -File tests\deep_tests.ps1
) else (
  echo [5/6] deep tests ^(0.15 GB fixture: scale, memory, concurrency^)
  powershell -NoProfile -ExecutionPolicy Bypass -File tests\deep_tests.ps1 -Gigabytes 0.15
)
if errorlevel 1 goto :fail
echo.

if "%MODE%"=="full" (
  echo [6/6] differential fuzz ^(2000 random cases x 2 seeds^)
  python tests\fuzz.py 2000 1
  if errorlevel 1 goto :fail
  python tests\fuzz.py 2000 2
  if errorlevel 1 goto :fail
) else (
  echo [6/6] differential fuzz ^(400 random cases x 2 seeds^)
  python tests\fuzz.py 400 1
  if errorlevel 1 goto :fail
  python tests\fuzz.py 400 2
  if errorlevel 1 goto :fail
)

echo.
echo ================================================
echo  ALL SUITES PASSED
echo ================================================
popd
exit /b 0

:fail
echo.
echo ================================================
echo  FAILED - see output above
echo ================================================
popd
exit /b 1
