@echo off
:: One-stop build + test + deploy for mn.yg.autolaunch plugin
:: Usage: double-click, or run from cmd. No AI needed.
setlocal enableextensions
cd /d "%~dp0"
set "PATH=D:\software_toolkit\02_development\mingw64\bin;%PATH%"
set "SDK=D:\Software_Toolkit\01_System_Tools\MayeNano\plugin\SDK"
set "DEST=D:\Software_Toolkit\01_System_Tools\MayeNano\plugin\mn.yg.autolaunch"
set DLL=mn.yg.autolaunch.dll

echo [1/5] preparing SDK header (strip MSVC-only pragmas) ...
if not exist build mkdir build
findstr /V /C:"#pragma region" /C:"#pragma endregion" "%SDK%\SDK_MN.hpp" > build\SDK_MN.hpp
if errorlevel 1 echo SDK header not found at %SDK% & exit /b 1

echo [2/5] compiling DLL ...
g++ -std=c++17 -O1 -shared -static -static-libgcc -static-libstdc++ -Wall -Wextra -DUNICODE -D_UNICODE -I"build" p_autolaunch.cpp -o %DLL% -lversion -lshell32 -luser32
if errorlevel 1 echo BUILD FAILED & exit /b 1

echo [3/5] rule unit tests ...
g++ -std=c++17 -O0 -static rule_test.cpp -o build\rule_test.exe
if errorlevel 1 echo TEST BUILD FAILED & exit /b 1
build\rule_test.exe > build\rule_test.out
findstr /C:"FAIL" build\rule_test.out >nul
if %errorlevel%==0 echo RULE TESTS FAILED, see build\rule_test.out & type build\rule_test.out & exit /b 1
echo      rule tests passed

echo [4/5] smoke test (takes ~30s) ...
g++ -std=c++17 -O0 -static -municode test_host.cpp -o build\test_host.exe
if errorlevel 1 echo HOST BUILD FAILED & exit /b 1
del /q autolaunch.log seen.txt rules.ini 2>nul
build\test_host.exe "%~dp0%DLL%"
if errorlevel 1 echo SMOKE TEST FAILED, see autolaunch.log & exit /b 1
del /q autolaunch.log seen.txt rules.ini 2>nul
echo      smoke test passed

echo [5/5] deploy ...
tasklist /FI "IMAGENAME eq Maye Nano.exe" /NH 2>nul | findstr /I "Maye" >nul
if %errorlevel%==0 (
    echo Maye Nano is RUNNING. Close it first, then run deploy.bat again.
    echo Or leave it closed and run: python deploy_and_cleanup.py
    exit /b 2
)
if not exist "%DEST%\%DLL%.bak-auto" copy /y "%DEST%\%DLL%" "%DEST%\%DLL%.bak-auto" >nul
copy /y "%DLL%" "%DEST%\%DLL%" >nul
fc /b "%DLL%" "%DEST%\%DLL%" >nul
if errorlevel 1 echo DEPLOY VERIFY FAILED & exit /b 1
echo DEPLOYED OK. Start Maye Nano and test: extract a new exe under D:\Software_Toolkit
endlocal
