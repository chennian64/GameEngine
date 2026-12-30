@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /MD /utf-8 /I src/CoreBase/include /I src/RenderCore/include /I src/SimCore/include /I src/ObjectDB/include /I src/ScriptRuntime/include /I src/AssetPacker/include /I build/_deps/nlohmann_json-src/include /I build/_deps/lua_src-src /I build/_deps/entt-src/src /I build/_deps/glfw-src/include tools/artgen/verify_hunter_native.cpp build/src/CoreBase/Release/CoreBase.lib build/src/RenderCore/Release/RenderCore.lib build/src/SimCore/Release/SimCore.lib build/src/ScriptRuntime/Release/ScriptRuntime.lib build/src/ObjectDB/Release/ObjectDB.lib build/Release/lua54.lib build/_deps/glfw-build/src/Release/glfw3.lib opengl32.lib winmm.lib windowscodecs.lib ole32.lib /Fe:build/verify_hunter_native.exe /Fo:build/verify_hunter_native.obj
if errorlevel 1 exit /b 1
build\verify_hunter_native.exe
