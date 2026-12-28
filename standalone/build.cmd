@echo off
rem Build only the native server and protocol probe. No game DLL or launcher.
setlocal EnableExtensions EnableDelayedExpansion
cd /d "%~dp0.." || exit /b 1
call external\core\tools\msvc.cmd || exit /b 1
set "OUT=out\dedicated"
if not exist "%OUT%" mkdir "%OUT%" || exit /b 1
set "NET=external\core\src\net"
set "GAME=src\game"
set "CXX=%MC_CXXFLAGS% /MP4 /Isrc /Iexternal\core\src /Iexternal\core\include /Fd%OUT%\compile.pdb /Fo%OUT%\\"
cl %CXX% %NET%\discovery.cpp %NET%\auth.cpp %NET%\correction.cpp %NET%\lobby.cpp %NET%\net_common.cpp %NET%\session.cpp ^
  %NET%\udp_transport.cpp %NET%\wire.cpp %NET%\remote_motion.cpp %NET%\playout.cpp %GAME%\game_info.cpp %GAME%\server_rules.cpp ^
  %GAME%\door_model.cpp %GAME%\parked_cars.cpp %GAME%\characters.cpp %GAME%\car_damage.cpp %GAME%\car_look.cpp %GAME%\world_items.cpp ^
  %GAME%\explosion_model.cpp %GAME%\throw_model.cpp %GAME%\police_model.cpp %GAME%\peer_pause.cpp ^
  %NET%\interest.cpp %NET%\replica.cpp %GAME%\player_motion.cpp %GAME%\traffic_model.cpp %GAME%\ped_model.cpp ^
  standalone\server.cpp standalone\probe.cpp || exit /b 1
set "OBJECTS="
for %%n in (discovery auth correction lobby net_common session udp_transport wire remote_motion playout game_info server_rules door_model parked_cars characters car_damage car_look world_items explosion_model throw_model police_model peer_pause interest replica player_motion traffic_model ped_model) do set "OBJECTS=!OBJECTS! %OUT%\%%n.obj"
lib /nologo /OUT:%OUT%\runtime.lib %OBJECTS% || exit /b 1
for %%n in (server probe) do (
  set "NAME=%%n"
  if "%%n"=="server" set "NAME=MafiaServer"
  link %MC_LDFLAGS% /SUBSYSTEM:CONSOLE /OUT:%OUT%\!NAME!.exe %OUT%\%%n.obj %OUT%\runtime.lib %MC_SYSLIBS% || exit /b 1
)
