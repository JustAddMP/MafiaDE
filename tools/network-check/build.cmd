@echo off
setlocal EnableExtensions
cd /d "%~dp0..\.." || exit /b 1
if not exist out\dedicated\runtime.lib (
  echo Build the matching native server with standalone\build.cmd first.
  exit /b 1
)
call external\core\tools\msvc.cmd || exit /b 1
set "OUT=tools\network-check\out"
if not exist "%OUT%" mkdir "%OUT%" || exit /b 1
cl %MC_CXXFLAGS% /Isrc /Iexternal\core\src /Iexternal\core\include /Fd%OUT%\compile.pdb /Fo%OUT%\peer.obj tools\network-check\peer.cpp || exit /b 1
link %MC_LDFLAGS% /SUBSYSTEM:CONSOLE /OUT:%OUT%\NetworkCheck.exe %OUT%\peer.obj out\dedicated\runtime.lib %MC_SYSLIBS% || exit /b 1
