@echo off
rem RehabSense app on this Windows laptop, in Chrome (or Edge).
rem Double-click to run. Logs go to build\devlogs\ so they can be read later.
rem
rem In the window that stays open:  r = hot reload, R = hot restart, q = quit.
rem Use "Demo" on the connect screen to see every tab without a sleeve.
rem Web Bluetooth in Chrome/Edge can also connect to a real sleeve.

setlocal
set "FLUTTER_BIN=C:\RESOURCES\apps\flutter\flutter\bin"
if exist "%FLUTTER_BIN%\flutter.bat" set "PATH=%FLUTTER_BIN%;%PATH%"
cd /d "%~dp0"
if not exist build\devlogs mkdir build\devlogs
set "LOG=build\devlogs"

echo [1/5] Enabling web support...
call flutter config --enable-web > "%LOG%\config.log" 2>&1

if not exist web (
  echo [2/5] Adding web and windows platform folders ^(one time^)...
  set "HAD_WIDGET_TEST="
  if exist test\widget_test.dart set "HAD_WIDGET_TEST=1"
  call flutter create --no-pub --platforms=web,windows --project-name rehabsense --org edu.usc.cse475 . > "%LOG%\create.log" 2>&1
  rem flutter create drops in a counter-app test that does not build against this app
  if not defined HAD_WIDGET_TEST if exist test\widget_test.dart del test\widget_test.dart
) else (
  echo [2/5] Platform folders already present.
)

echo [3/5] flutter pub get...
call flutter pub get > "%LOG%\pub.log" 2>&1
if errorlevel 1 (
  type "%LOG%\pub.log"
  echo pub get failed - see above.
  pause
  exit /b 1
)

echo [4/5] flutter analyze and flutter test ^(results in %LOG%^)...
call flutter analyze > "%LOG%\analyze.log" 2>&1
call flutter test > "%LOG%\test.log" 2>&1
call flutter devices > "%LOG%\devices.log" 2>&1

set "TARGET=chrome"
findstr /i /c:"(web)" "%LOG%\devices.log" | findstr /i "chrome" > nul || set "TARGET=edge"

echo [5/5] Launching in %TARGET%...
echo done > "%LOG%\ready.flag"
call flutter run -d %TARGET% 2>&1
rem Closes on its own after 2 minutes so a failed build never leaves a window waiting.
timeout /t 120
