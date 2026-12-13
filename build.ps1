# Windows 原生构建：Visual Studio (MSVC) 编译 exe + WiX 打 MSI
# 需要：Visual Studio 2019/2022（勾选“使用 C++ 的桌面开发”，自带 CMake）、.NET SDK 6+（用来装 WiX）
# 用法：powershell -ExecutionPolicy Bypass -File build.ps1
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot
$version = (Get-Content VERSION -Raw).Trim()

# 1. 找 CMake（PATH 里没有就用 VS 自带的）
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
if (-not $cmake) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw '没找到 Visual Studio，请先安装（含“使用 C++ 的桌面开发”）' }
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
    if (-not (Test-Path $cmake)) { throw '没找到 CMake，请在 VS 安装器里勾选“适用于 Windows 的 C++ CMake 工具”' }
}

# 2. 编译 exe（MSVC，静态运行库）
& $cmake -S . -B build -A x64
if ($LASTEXITCODE) { throw 'cmake 配置失败' }
& $cmake --build build --config Release
if ($LASTEXITCODE) { throw '编译失败' }
Copy-Item build\Release\InputHistory.exe . -Force

# 3. 打 MSI（WiX v5，没有就自动装成 dotnet 全局工具）
if (-not (Get-Command wix -ErrorAction SilentlyContinue)) {
    dotnet tool install --global wix --version 5.0.2
    $env:PATH += ";$env:USERPROFILE\.dotnet\tools"
}
wix build installer\InputHistory.wxs -arch x64 -d Version=$version -d ExePath=InputHistory.exe -o InputHistory.msi
if ($LASTEXITCODE) { throw 'MSI 打包失败' }

Get-Item InputHistory.exe, InputHistory.msi | Select-Object Name, Length
