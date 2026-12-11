@echo off
setlocal
set "ROOT=%~dp0"
start "" "%ROOT%python\pythonw.exe" "%ROOT%share\f3d-clip\f3d_clip_win.py" %*
exit /b 0
