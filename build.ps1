# Windows 一键构建 exe + MSI，两种编译方式任选：
#   Visual Studio (MSVC)：需要 VS 2019/2022（勾选“使用 C++ 的桌面开发”）
#   Python + zig       ：只需要 Python 3，不用装 VS
# 打 MSI 需要 .NET SDK 6+（第一次自动安装 WiX v5）
#
# 用法：
#   powershell -ExecutionPolicy Bypass -File build.ps1              # 自动：有 VS 用 VS，没有就用 Python
#   powershell -ExecutionPolicy Bypass -File build.ps1 -Compiler vs
#   powershell -ExecutionPolicy Bypass -File build.ps1 -Compiler py
#   加 -NoMsi 只出 exe（不需要 .NET）
param(
    [ValidateSet('auto', 'vs', 'py')][string]$Compiler = 'auto',
    [switch]$NoMsi
)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$version = (Get-Content VERSION -Raw).Trim()

function Find-VsCMake {
    $c = (Get-Command cmake -ErrorAction SilentlyContinue).Source
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { return $null }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { return $null }
    if ($c) { return $c }
    $c = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    if (Test-Path $c) { return $c }
    return $null
}

if ($Compiler -eq 'auto') {
    if (Find-VsCMake) { $Compiler = 'vs' }
    elseif (Get-Command python -ErrorAction SilentlyContinue) { $Compiler = 'py' }
    else { throw '既没找到 Visual Studio（含 C++ 桌面开发和 CMake），也没找到 Python 3，至少装一个' }
}
Write-Host "== 编译方式：$Compiler，版本 $version"

if ($Compiler -eq 'vs') {
    $cmake = Find-VsCMake
    if (-not $cmake) { throw '没找到 Visual Studio 的 C++ 工具或 CMake，请在 VS 安装器里勾选“使用 C++ 的桌面开发”' }
    & $cmake -S . -B build -A x64
    if ($LASTEXITCODE) { throw 'cmake 配置失败' }
    & $cmake --build build --config Release
    if ($LASTEXITCODE) { throw '编译失败' }
    Copy-Item build\Release\InputHistory.exe . -Force
} else {
    python -m pip install --quiet ziglang==0.17.1 pillow
    if ($LASTEXITCODE) { throw 'pip 安装 ziglang/pillow 失败' }
    python mkicon.py
    if ($LASTEXITCODE) { throw '生成图标资源失败' }
    Push-Location src
    python -m ziglang c++ -target x86_64-windows-gnu -O2 -s -std=c++17 -municode "-Wl,--subsystem,windows" main.cpp app.res -o ..\InputHistory.exe -lole32 -loleaut32 -luuid -luser32 -lshell32 -lgdi32 -lwtsapi32 -luserenv -ladvapi32 -lcomctl32
    $rc = $LASTEXITCODE
    Pop-Location
    if ($rc) { throw '编译失败' }
}

if (-not $NoMsi) {
    if (-not (Get-Command wix -ErrorAction SilentlyContinue)) {
        if (-not (Get-Command dotnet -ErrorAction SilentlyContinue)) { throw '打 MSI 需要 .NET SDK 6+；只要 exe 的话加 -NoMsi' }
        dotnet tool install --global wix --version 5.0.2
        $env:PATH += ";$env:USERPROFILE\.dotnet\tools"
    }
    wix build installer\InputHistory.wxs -arch x64 -d Version=$version -d ExePath=InputHistory.exe -o InputHistory.msi
    if ($LASTEXITCODE) { throw 'MSI 打包失败' }
}

Get-Item InputHistory.exe, InputHistory.msi -ErrorAction SilentlyContinue | Select-Object Name, Length
