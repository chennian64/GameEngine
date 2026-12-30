@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /MD /utf-8 /I src/CoreBase/include /I build/_deps/nlohmann_json-src/include tools/artgen/verify_wmap_native.cpp build/src/CoreBase/Release/CoreBase.lib /Fe:build/verify_wmap_native.exe /Fo:build/verify_wmap_native.obj
if errorlevel 1 exit /b 1
build\verify_wmap_native.exe assets/wce_hd_art.wmap assets/maps/azeroth_bastion_td.wmap
