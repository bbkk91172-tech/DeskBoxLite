$ErrorActionPreference = "Stop"
$ProjectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $ProjectDir
$BackupsDir = Join-Path (Split-Path -Parent $ProjectDir) "backups"
$SnapshotPs1 = Join-Path $BackupsDir "snapshot.ps1"

Write-Host "==================================================" -ForegroundColor Cyan
Write-Host "  DeskBoxLite 本地编译与单元测试" -ForegroundColor Cyan
Write-Host "==================================================" -ForegroundColor Cyan

if ($env:MINGW_BIN -and (Test-Path (Join-Path $env:MINGW_BIN "g++.exe"))) {
    $env:Path = "$env:MINGW_BIN;$env:Path"
}

function Find-Tool {
    param([string]$Name, [string[]]$ExtraDirs = @())
    $cmd = Get-Command $Name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    foreach ($d in $ExtraDirs) {
        $p = Join-Path $d $Name
        if (Test-Path $p) { return $p }
    }
    return $null
}

$extraBins = @("D:\mingw64\mingw64\bin", "C:\ProgramData\mingw64\mingw64\bin", "C:\mingw64\bin", "C:\msys64\mingw64\bin")
$makeExe = Find-Tool "mingw32-make.exe" $extraBins
if (-not $makeExe) { $makeExe = Find-Tool "make.exe" $extraBins }
$gppExe = Find-Tool "g++.exe" $extraBins

if (-not $makeExe -or -not $gppExe) {
    Write-Host "[错误] 未找到 mingw32-make 或 g++ 编译器。" -ForegroundColor Red
    Write-Host "请把 MinGW 的 bin 目录加入系统 PATH，或设置环境变量 MINGW_BIN 后重试。"
    Write-Host "常见位置：C:\ProgramData\mingw64\mingw64\bin"
    Read-Host "按回车退出"
    exit 1
}

$gppDir = Split-Path -Parent $gppExe
if ($env:Path -notlike "*$gppDir*") { $env:Path = "$gppDir;$env:Path" }

Write-Host "使用 make: $makeExe"
Write-Host "使用 g++:  $gppExe"
& $gppExe --version | Select-Object -First 1
Write-Host ""

$running = Get-Process -Name "DeskBoxLite" -ErrorAction SilentlyContinue
if ($running) {
    Write-Host "[提示] 检测到 DeskBoxLite.exe 正在运行，运行中的 exe 被锁定会导致链接覆盖失败。" -ForegroundColor Yellow
    Write-Host "建议先右键任务栏托盘的 DeskBoxLite 图标选择「退出」。"
    $ans = Read-Host "仍要继续尝试编译吗？输入 Y 继续，其它键退出"
    if ($ans -notmatch '^[Yy]$') { exit 0 }
}

if (Test-Path $SnapshotPs1) {
    Write-Host "正在备份当前工程快照到 backups\snapshots\ ..."
    & powershell -NoProfile -ExecutionPolicy Bypass -File $SnapshotPs1 -Action backup -Label before_compile
    & powershell -NoProfile -ExecutionPolicy Bypass -File $SnapshotPs1 -Action baseline-archive
}

$keepData = Join-Path $env:TEMP ("dbl_build_data_" + [guid]::NewGuid().ToString("N"))
$hasData = Test-Path (Join-Path $ProjectDir "build\data")
if ($hasData) {
    Copy-Item -Path (Join-Path $ProjectDir "build\data") -Destination $keepData -Recurse -Force
}

$buildExit = 1
try {
    Write-Host "正在清理并重新编译主程序与单元测试..."
    & $makeExe clean
    & $makeExe all tests
    $buildExit = $LASTEXITCODE
} finally {
    if (Test-Path $keepData) {
        $dataDest = Join-Path $ProjectDir "build\data"
        New-Item -ItemType Directory -Force -Path $dataDest | Out-Null
        Copy-Item -Path (Join-Path $keepData "*") -Destination $dataDest -Recurse -Force
        Remove-Item -Path $keepData -Recurse -Force -ErrorAction SilentlyContinue
    }
}

if ($buildExit -ne 0) {
    Write-Host ""
    Write-Host "[失败] 编译出错，请把上方编译器报错信息发给我修复。" -ForegroundColor Red
    Write-Host "你的原始源码与 build\data 已在 backups\snapshots\ 中保留备份。"
    Read-Host "按回车退出"
    exit $buildExit
}

Write-Host ""
Write-Host "正在运行核心单元测试..."
& $makeExe run-tests
if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "[失败] 单元测试未全部通过。" -ForegroundColor Red
    Read-Host "按回车退出"
    exit $LASTEXITCODE
}

Write-Host ""
Write-Host "[成功] 编译与核心单元测试全部通过！（build\data 用户配置已完整保留）" -ForegroundColor Green
$openAns = Read-Host "是否立即启动 DeskBoxLite 并打开新版左侧导航栏设置窗口？(Y=是, N=否)"
if ($openAns -notmatch '^[Yy]$') { exit 0 }

$stillRunning = Get-Process -Name "DeskBoxLite" -ErrorAction SilentlyContinue
if ($stillRunning) {
    Write-Host "[提示] 检测到仍在运行的 DeskBoxLite 实例，单实例保护会唤起旧进程。" -ForegroundColor Yellow
    Write-Host "请先从托盘右键「退出」旧实例，然后双击 build\DeskBoxLite.exe，或在终端运行："
    Write-Host "  & `"$ProjectDir\build\DeskBoxLite.exe`" --open-settings"
    Read-Host "按回车关闭本窗口"
    exit 0
}

Start-Process -FilePath (Join-Path $ProjectDir "build\DeskBoxLite.exe") -ArgumentList "--open-settings"
