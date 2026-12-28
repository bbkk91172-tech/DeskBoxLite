$ErrorActionPreference = "Stop"
$InstallerDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$ProjectDir = Split-Path -Parent $InstallerDir
$RootDir = Split-Path -Parent $ProjectDir
$OutDir = Join-Path $RootDir "安装包"
$BuildDir = Join-Path $ProjectDir "build"
$ObjDir = Join-Path $BuildDir "obj\installer"

if (-not (Test-Path (Join-Path $BuildDir "DeskBoxLite.exe"))) {
    throw "未找到 build\DeskBoxLite.exe，请先编译主程序。"
}

New-Item -ItemType Directory -Force -Path $ObjDir | Out-Null
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$resObj = Join-Path $ObjDir "setup.res.o"
$outExe = Join-Path $OutDir "DeskBoxLite_Setup.exe"

Write-Host "正在嵌入主程序与图标资源..."
& windres -I $InstallerDir -i (Join-Path $InstallerDir "setup.rc") -o $resObj
if ($LASTEXITCODE -ne 0) { throw "windres 编译资源失败" }

Write-Host "正在编译安装程序 DeskBoxLite_Setup.exe..."
& g++ -std=c++20 -O2 -Wall -Wextra -DUNICODE -D_UNICODE -DNOMINMAX -municode -mwindows -s `
    -static-libgcc -static-libstdc++ "-Wl,-Bstatic" -lpthread "-Wl,-Bdynamic" `
    -o $outExe (Join-Path $InstallerDir "setup_main.cpp") $resObj `
    -ld2d1 -ldwrite -ldwmapi -lcomctl32 -luxtheme -lshell32 -lole32 -loleaut32 -luuid -lgdi32 -luser32 -ladvapi32
if ($LASTEXITCODE -ne 0) { throw "g++ 编译安装程序失败" }

Write-Host ("编译成功：{0} ({1:N2} MB)" -f $outExe, ((Get-Item $outExe).Length / 1MB))
