# Windows 一键构建 exe（MSI 需要 wixl/msitools，请用 WSL 运行 build.sh 或交给 GitHub Actions）
# 用法：powershell -ExecutionPolicy Bypass -File build.ps1
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
python -m pip install --quiet ziglang==0.17.1 pillow
python mkicon.py
Push-Location src
python -m ziglang c++ -target x86_64-windows-gnu -O2 -s -std=c++17 -municode "-Wl,--subsystem,windows" main.cpp app.res -o ..\InputHistory.exe -lole32 -loleaut32 -luuid -luser32 -lshell32 -lgdi32 -lwtsapi32 -luserenv -ladvapi32 -lcomctl32
Pop-Location
Get-Item InputHistory.exe | Select-Object Name, Length
Write-Host '免安装运行：.\InputHistory.exe --run    装成服务（管理员）：.\InputHistory.exe --install'
