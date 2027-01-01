@echo off
rem BSPlayer on the Samsung Galaxy Grand Duos GT-I9082, over the data cable.
rem Double-click for the menu, or:  BSPlayer-GT-I9082.cmd install|online|android|remove|log|status|clean [/y]
rem The work on the phone is done by files\sysinstall; this only finds the phone,
rem copies the files and shows what it says.
setlocal EnableExtensions DisableDelayedExpansion
title BSPlayer for the GT-I9082
cd /d "%~dp0"
set "URL=https://github.com/bhagu99/BSPlayer/releases/latest/download"
set "LIST=GT-I9082-update.txt"
set "T=/data/local/tmp/bsplayer"
set "YES="
if /i "%~2"=="/y" set "YES=1"
if not exist "files\sysinstall" (
	echo The folder "files" is missing. Unpack the whole ZIP file first, then start this again.
	goto :bad
)
call :find_adb || goto :bad
if not "%~1"=="" (
	call :phone || goto :bad
	call :do_%~1 || goto :bad
	goto :good
)

:menu
echo.
echo  BSPlayer for the Samsung Galaxy Grand Duos GT-I9082
echo  ---------------------------------------------------
call :package
echo  1  Install or update BSPlayer from this folder (%VERSION%)
echo  2  Look on the internet for a newer version, and install it
echo  3  Start Android once (the next restart is BSPlayer again)
echo  4  Remove BSPlayer: Android starts by itself again
echo  5  Save BSPlayer's log files in this folder
echo  6  Show what is installed on the phone
echo  7  Delete Android from the phone for good
echo  0  End
echo.
set "N="
set /p "N=Number: "
if "%N%"=="0" exit /b 0
set "A="
if "%N%"=="1" set "A=install"
if "%N%"=="2" set "A=online"
if "%N%"=="3" set "A=android"
if "%N%"=="4" set "A=remove"
if "%N%"=="5" set "A=log"
if "%N%"=="6" set "A=status"
if "%N%"=="7" set "A=clean"
if not defined A goto :menu
call :phone && call :do_%A%
goto :menu

rem ---------------- actions ----------------

:do_install
call :package
if not exist "files\%FILE%" (
	echo The package files\%FILE% is missing.
	exit /b 1
)
echo.
echo BSPlayer %VERSION% becomes the system of this phone: it starts by itself.
echo Android stays on the phone ("Start Android" in BSPlayer, or 3 in this menu),
echo unless you have deleted it.
echo Music, photos, contacts and messages stay. Keep the cable connected.
call :ask "Go on" || exit /b 1
call :copy || exit /b 1
if not exist "backup\start-partition.img" call :backup || exit /b 1
echo Copying the package to the phone...
"%ADB%" -s %S% push "files\%FILE%" %T%/package.tar.gz || exit /b 1
call :run "install %T%/package.tar.gz %SHA256%" || exit /b 1
"%ADB%" -s %S% shell "rm -rf %T%"
echo.
echo Restarting the phone...
"%ADB%" -s %S% reboot
call :wait || exit /b 1
call :do_status
exit /b 0

:do_online
echo Looking for a newer version...
call :package
set "OLD=%VERSION%"
if not exist "files\new" mkdir "files\new"
powershell -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; [Net.ServicePointManager]::SecurityProtocol='Tls12'; $ProgressPreference='SilentlyContinue'; try { Invoke-WebRequest -UseBasicParsing '%URL%/%LIST%' -OutFile 'files\new\%LIST%' } catch { if ($_.Exception.Response -and [int]$_.Exception.Response.StatusCode -eq 404) { 'No version for this phone has been published yet.' } else { 'No answer: ' + $_.Exception.Message }; exit 1 }; $h=@{}; Get-Content 'files\new\%LIST%' | ForEach-Object { $k,$v=$_ -split '=',2; $h[$k]=$v }; if ($h.version -notmatch '^[0-9.]+$' -or $h.file -notmatch '^[\w.-]+$' -or $h.sha256 -notmatch '^[0-9a-f]{64}$') { 'The list of versions is not right.'; exit 1 }; if ((Test-Path ('files\' + $h.file)) -and [version]$h.version -le [version]'%OLD%') { 'This folder already has the newest version (%OLD%).'; exit 0 }; 'Downloading BSPlayer ' + $h.version + '...'; Invoke-WebRequest -UseBasicParsing ('%URL%/' + $h.file) -OutFile ('files\new\' + $h.file); if ((Get-FileHash ('files\new\' + $h.file) -Algorithm SHA256).Hash -ne $h.sha256) { 'The download is damaged. Try again.'; exit 1 }; Move-Item -Force ('files\new\' + $h.file) 'files\'; Move-Item -Force 'files\new\%LIST%' 'files\'"
if errorlevel 1 exit /b 1
call :do_install
exit /b %errorlevel%

:do_android
call :noandroid && exit /b 1
echo Starting Android...
"%ADB%" -s %S% reboot recovery
echo When you restart the phone from Android, BSPlayer comes back.
exit /b 0

:do_remove
echo.
echo Android starts by itself again. BSPlayer's settings and messages stay in /data/bsplayer.
call :noandroid && exit /b 1
call :ask "Remove BSPlayer" || exit /b 1
call :copy || exit /b 1
call :run "remove" || exit /b 1
"%ADB%" -s %S% shell "rm -rf %T%"
"%ADB%" -s %S% reboot
echo The phone starts Android now.
exit /b 0

:do_clean
call :package
if not exist "files\%FILE%" (
	echo The package files\%FILE% is missing.
	exit /b 1
)
echo.
echo This deletes Android from the phone FOR GOOD: its apps, the apps you installed, all
echo their data (contacts, messages and accounts of Android too) and its system programs.
echo It cannot be undone, and BSPlayer cannot be removed afterwards. Music, videos, photos
echo and downloads stay, and so do BSPlayer's own contacts, messages and settings.
echo The phone must run BSPlayer %VERSION% now.
call :ask "Delete Android for good" || exit /b 1
call :copy || exit /b 1
echo Copying the package to the phone...
"%ADB%" -s %S% push "files\%FILE%" %T%/package.tar.gz || exit /b 1
call :run "clean %T%/package.tar.gz %SHA256%" || exit /b 1
"%ADB%" -s %S% shell "rm -rf %T%"
"%ADB%" -s %S% reboot
call :wait || exit /b 1
call :do_status
exit /b 0

:do_log
for /f %%d in ('powershell -NoProfile -Command "Get-Date -Format yyyy-MM-dd-HHmmss"') do set "D=log-%%d"
mkdir "%D%"
call :su "rm -rf %T%-log; cp -r /data/bsplayer/log %T%-log; dmesg > %T%-log/kernel.txt; chmod -R 777 %T%-log"
"%ADB%" -s %S% pull %T%-log "%D%"
call :su "rm -rf %T%-log"
echo The log files are in "%D%". They can have phone numbers in them: look before you send them to somebody.
exit /b 0

:do_status
call :copy || exit /b 1
call :su "%T%/busybox sh %T%/sysinstall status"
"%ADB%" -s %S% shell "rm -rf %T%"
exit /b 0

rem ---------------- parts ----------------

:noandroid
"%ADB%" -s %S% shell "su -c 'ls /data/bsplayer/no-android'" | findstr /c:"No such" >nul && exit /b 1
echo Android was deleted from this phone. BSPlayer is its only system.
exit /b 0

:package
set "VERSION=" & set "FILE=" & set "SHA256="
for /f "usebackq tokens=1,2 delims==" %%a in ("files\%LIST%") do (
	if "%%a"=="version" set "VERSION=%%b"
	if "%%a"=="file" set "FILE=%%b"
	if "%%a"=="sha256" set "SHA256=%%b"
)
exit /b 0

:ask
if defined YES exit /b 0
set "R="
set /p "R=%~1? (y/n) "
if /i "%R%"=="y" exit /b 0
if /i "%R%"=="yes" exit /b 0
echo Nothing was changed.
exit /b 1

:su
"%ADB%" -s %S% shell "su -c '%~1'"
exit /b 0

rem the small programs the phone needs for the work
:copy
"%ADB%" -s %S% shell "rm -rf %T%; mkdir -p %T%"
"%ADB%" -s %S% push "files\sysinstall" %T%/sysinstall >nul 2>&1
"%ADB%" -s %S% push "files\busybox" %T%/busybox >nul 2>&1
"%ADB%" -s %S% shell "chmod 755 %T%/busybox; ls %T%/busybox" | findstr /r "busybox.*No" >nul && (
	echo The files could not be copied to the phone.
	exit /b 1
)
exit /b 0

rem runs sysinstall; its last line says how it went
:run
call :su "BSP_BUSYBOX=%T%/busybox %T%/busybox sh %T%/sysinstall %~1 2>&1 | %T%/busybox tee %T%/result"
"%ADB%" -s %S% shell "su -c 'cat %T%/result'" | findstr /b /c:"ok " >nul && exit /b 0
echo.
echo It did not work; see the line that starts with "err".
exit /b 1

:backup
echo Saving the phone's two start partitions in the folder "backup"...
if not exist backup mkdir backup
call :su "%T%/busybox sh %T%/sysinstall backup %T%"
"%ADB%" -s %S% pull %T%/start-partition.img "backup\start-partition.img" >nul 2>&1
"%ADB%" -s %S% pull %T%/recovery-partition.img "backup\recovery-partition.img" >nul 2>&1
for %%f in ("backup\start-partition.img" "backup\recovery-partition.img") do (
	if not exist %%f goto :nobackup
	if not "%%~zf"=="8388608" goto :nobackup
)
"%ADB%" -s %S% shell "rm -f %T%/start-partition.img %T%/recovery-partition.img"
exit /b 0
:nobackup
if exist "backup\start-partition.img" del "backup\start-partition.img"
echo The backup did not work. Nothing was changed on the phone.
echo Unplug the cable, plug it in again and start this once more.
exit /b 1

:find_adb
set "ADB="
if exist "files\platform-tools\adb.exe" set "ADB=%cd%\files\platform-tools\adb.exe"
if not defined ADB for /f "delims=" %%p in ('where adb 2^>nul') do if not defined ADB set "ADB=%%p"
if defined ADB exit /b 0
echo This needs "adb", Google's program for the data cable (about 7 MB).
call :ask "Download it from Google now" || exit /b 1
powershell -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; [Net.ServicePointManager]::SecurityProtocol='Tls12'; $ProgressPreference='SilentlyContinue'; Invoke-WebRequest -UseBasicParsing 'https://dl.google.com/android/repository/platform-tools-latest-windows.zip' -OutFile 'files\adb.zip'; Expand-Archive 'files\adb.zip' 'files' -Force; Remove-Item 'files\adb.zip'"
if not exist "files\platform-tools\adb.exe" (
	echo The download did not work.
	exit /b 1
)
set "ADB=%cd%\files\platform-tools\adb.exe"
exit /b 0

rem finds the GT-I9082 among everything that is connected
:phone
set "S=" & set "SEEN="
"%ADB%" start-server >nul 2>&1
for /f "skip=1 tokens=1,2" %%a in ('call "%ADB%" devices') do call :one %%a %%b
if not defined S (
	if not defined SEEN (
		echo.
		echo No phone found. Connect the GT-I9082 with a data cable and switch it on.
		echo In Android: Settings, About phone, tap "Build number" 7 times; then
		echo Settings, Developer options, switch on "USB debugging".
		echo If it still is not found, Windows needs Samsung's USB driver.
	)
	exit /b 1
)
"%ADB%" -s %S% shell "su -c id" | findstr /c:"uid=0" >nul && exit /b 0
echo The phone did not give root rights. Android must be rooted (SuperSU), and the
echo question on the phone's screen must be answered with "Grant". Then try again.
exit /b 1

:one
if "%2"=="unauthorized" (
	set "SEEN=1"
	echo Allow USB debugging on the phone's screen, then try again.
	exit /b 0
)
if not "%2"=="device" exit /b 0
"%ADB%" -s %1 shell getprop ro.product.model | findstr /c:"GT-I9082" >nul && set "S=%1" && exit /b 0
set "SEEN=1"
echo The device connected is not a GT-I9082. Nothing is changed on it.
exit /b 0

:wait
echo Waiting for the phone (about a minute)...
timeout /t 15 /nobreak >nul 2>&1 || ping -n 16 127.0.0.1 >nul
for /l %%i in (1,1,45) do (
	for /f %%s in ('call "%ADB%" -s %S% get-state 2^>nul') do if "%%s"=="device" (
		ping -n 9 127.0.0.1 >nul
		exit /b 0
	)
	ping -n 3 127.0.0.1 >nul
)
echo The phone did not come back yet. Look at its screen.
exit /b 1

:good
exit /b 0
:bad
if "%~1"=="" pause
exit /b 1
