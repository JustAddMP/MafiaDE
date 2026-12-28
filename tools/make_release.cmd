@echo off
rem Builds MafiaCoop (with core from external\core), runs every automated test and packages the player zip and a
rem separate symbols zip (PDBs, for reading crash dumps of this build):
rem   out\release\MafiaCoop-<version>.zip
rem   out\release\MafiaCoop-<version>-symbols.zip
rem   out\release\MafiaServer-<version>.zip and SHA256SUMS-<version>.txt
rem Usage: tools\make_release.cmd <version>   e.g. tools\make_release.cmd 0.10.0
rem The version must match modVersion in src\game\game_info.cpp. No game is started.
setlocal
if "%~1"=="" ( echo Usage: %~nx0 ^<version^> & exit /b 1 )
set "ROOT=%~dp0.."
set "CORE=%ROOT%\external\core"
set "VER=%~1"
findstr /c:".modVersion = \"%VER%\"" "%ROOT%\src\game\game_info.cpp" >nul || (
    echo modVersion in src\game\game_info.cpp is not %VER%. & exit /b 1 )
call "%ROOT%\build.cmd" || ( echo Build failed. & exit /b 1 )
call "%CORE%\build.cmd" || ( echo Core build failed. & exit /b 1 )
rem core's automated tests (steam_smoke is manual: it needs Steam and a steam_api64.dll copy)
for %%T in (net_server net_private net_dedicated net_loopback net_password net_kick net_reconnect net_lobby net_interest net_motion net_latency core_trace net_fuzz pending_join steam_friends pad_nav ui_prompts crash_dump launcher_args config_set test_input proxy_test net_replica update_check zip_writer session_diag session_log net_sim) do (
    "%CORE%\out\%%T.exe" >nul 2>&1 || ( echo core test %%T failed. & exit /b 1 )
    echo core test %%T: ok
)
"%ROOT%\out\proxy_test.exe" >nul 2>&1 || ( echo proxy_test failed. & exit /b 1 )
echo proxy_test: ok
rem our own unit tests (tests\*.cpp, built by build.cmd)
for %%f in ("%ROOT%\tests\*.cpp") do (
    "%ROOT%\out\%%~nf.exe" >nul 2>&1 || ( echo test %%~nf failed. & exit /b 1 )
    echo test %%~nf: ok
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%ROOT%\tools\package_release.ps1" -Version "%VER%" || exit /b 1
endlocal
exit /b 0
