# Run in a real desktop session after building. Close the normal launcher first.
# Config and snapshot files are private to this run. The executable still uses
# the real window manager, taskbar, hotkey API and (when present) Everything IPC.
[CmdletBinding()]
param()
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'build\Lume.exe'
if (!(Test-Path -LiteralPath $exe)) { throw 'Build Lume first.' }
if (Get-Process -Name Lume -ErrorAction SilentlyContinue) { throw 'Close Lume before this test.' }
$work = Join-Path $root ('build\desktop-' + [guid]::NewGuid().ToString('N'))
$files = Join-Path $work 'files'
$index = Join-Path $work 'index'
$profileDir = Join-Path $work 'profile'
New-Item -ItemType Directory -Path $files,$index,$profileDir -Force | Out-Null
Set-Content -LiteralPath (Join-Path $files 'lumetest-document.txt') -Value 'fixture'
$previous = $env:APPDATA

function Invoke-LauncherProbe([string]$Name, [string[]]$Options, [string[]]$Expected) {
    $log = Join-Path $work "$Name.log"
    $arguments = @('--debug', '--ms=1200', "--file-root=$files", "--index-dir=$index",
                   "--log=$log") + $Options
    & $exe @arguments | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "$Name exited with $LASTEXITCODE" }
    $content = Get-Content -LiteralPath $log -Raw -Encoding UTF8
    foreach ($pattern in $Expected) {
        if ($content -notmatch $pattern) { throw "Missing $pattern in $log" }
    }
    Write-Host "$Name PASS"
}

try {
    $env:APPDATA = $profileDir
    Invoke-LauncherProbe 'local' @('--show','--type=lumetest','--hover-row=1') @(
        '热键已注册', '托盘图标已创建', '搜索完成: local #\d+ 文件 1 条', '悬停: 行 1 lumetest-document.txt')
    Invoke-LauncherProbe 'tray' @('--tray-click','--no-anim') @(
        '托盘左键: 显示窗口', '忽略重复通知', '唤出起始帧: offset=0 alpha=1\.00')
    Invoke-LauncherProbe 'filter' @('--show','--query=start','--keys=tab,down,esc') @(
        '筛选: 应用程序', '隐藏窗口', '设置已保存')
    Invoke-LauncherProbe 'settings' @('--settings-probe=121,134,132,120,150,130') @(
        '设置首帧准备: visible=0 page=0', '设置窗已打开', '设置已保存')
    $config = Get-Content (Join-Path $profileDir 'Lume\settings.conf') -Encoding UTF8
    if ($config -notcontains 'showAnim=0' -or $config -notcontains 'filterActive=1') {
        throw 'Settings did not persist'
    }
    Invoke-LauncherProbe 'restart' @('--show','--query=start','--compose=zhong') @(
        'active=1', '唤出动画: 关闭')
    $result = & $exe --filter=all --everything-check=notepad | Out-String
    if ($result -notmatch 'available=[01] db_loaded=') { throw 'No Everything diagnostic output' }
    if ($result -match 'available=1 db_loaded=1') {
        Invoke-LauncherProbe 'external' @('--file-search=everything','--filter=all','--show','--type=notepad') @(
            '搜索完成: Everything #\d+ 文件 [1-9]\d* 条')
    } else {
        Write-Host 'Everything SKIP (unavailable)'
    }
} finally {
    $env:APPDATA = $previous
    Write-Host "Logs: $work"
}
