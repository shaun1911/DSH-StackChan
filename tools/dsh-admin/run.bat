@echo off
chcp 65001 >nul
cd /d "%~dp0"
python dsh_admin.py %1
if errorlevel 1 pause

