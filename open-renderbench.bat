@echo off
rem Opens the RenderBench project in the editor. The editor is built from the game project,
rem see "Build and run" in CLAUDE.md. Pass Release to use that build: open-renderbench.bat Release
setlocal
set CONFIGURATION=%1
if "%CONFIGURATION%"=="" set CONFIGURATION=Debug

set EDITOR=D:\LynxSandboxGame\build\bin\%CONFIGURATION%\editor.exe
if not exist "%EDITOR%" (
    echo %EDITOR% does not exist. Build it first: cmake --build --preset debug, in D:\LynxSandboxGame.
    pause
    exit /b 1
)

start "" "%EDITOR%" "%~dp0samples\RenderBench\RenderBench.lxproj"
