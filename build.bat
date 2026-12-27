@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cd /d "%~dp0"
cl /nologo /TC /std:c11 /utf-8 /O1 /GS- /Gs9999999 /Gy /GF /Zc:wchar_t /DUNICODE /D_UNICODE /c notepad.c /Fonotepad.obj
if errorlevel 1 exit /b 1
rc /nologo /fo notepad.res notepad.rc
if errorlevel 1 exit /b 1
link /nologo /NODEFAULTLIB /SUBSYSTEM:WINDOWS /ENTRY:entry /OPT:REF /OPT:ICF /INCREMENTAL:NO /RELEASE /OUT:notepad.exe notepad.obj notepad.res kernel32.lib user32.lib gdi32.lib
if errorlevel 1 exit /b 1
for %%F in (notepad.exe) do echo %%~zF bytes
