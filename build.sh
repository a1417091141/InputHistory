#!/bin/bash
# 编译 exe + 打 MSI（wixl 丢中文，事后用 msibuild 以 UTF-8 码页补中文名）
set -e
cd "$(dirname "$0")"
python3 mkicon.py
(cd src && python3 -m ziglang c++ -target x86_64-windows-gnu -O2 -s -std=c++17 -municode -Wl,--subsystem,windows main.cpp app.res -o ../InputHistory.exe -lole32 -loleaut32 -luuid -luser32 -lshell32 -lgdi32 -lwtsapi32 -luserenv -ladvapi32 -lcomctl32)
wixl -a x64 -D Version=$(tr -d "\r\n " < VERSION) -o InputHistory.msi InputHistory.wxs
mkdir -p idt
printf '\r\n\r\n936\t_ForceCodepage\r\n' > idt/fc936.idt
msiinfo export InputHistory.msi Property | sed 's/^ProductName\tInputHistory/ProductName\t输入历史 InputHistory/' > idt/P8.idt
msiinfo export InputHistory.msi Shortcut | sed 's/^SettingsShortcut\tProgramMenuFolder\t\t/SettingsShortcut\tProgramMenuFolder\tSRYLS|输入历史\t/' > idt/S8.idt
msibuild InputHistory.msi -i idt/fc936.idt
msibuild InputHistory.msi -i idt/P8.idt
msibuild InputHistory.msi -i idt/S8.idt
ls -la InputHistory.exe InputHistory.msi
