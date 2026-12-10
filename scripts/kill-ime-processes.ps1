# 结束占用 JyutIME 输入法 DLL 的进程的一键脚本。
# （结构参考 replace-ime-dll.ps1）
#
# 背景：TSF 输入法 DLL 被加载后，Windows 不允许直接覆盖/删除同名文件，
# 重新编译或替换 DLL 会报"无法打开 JyutIME.dll"。本脚本找出所有加载了
# JyutIME.dll 的进程（含资源管理器）并结束；资源管理器结束后自动重启，
# 之后即可重新编译/替换 DLL。
#
# 用法：
#   结束JyutIME进程.bat
#   结束JyutIME进程.bat -List
#
# 参数：
#   -List   只列出占用进程，不结束任何进程
#
# 注意：不区分进程——凡是加载了 JyutIME.dll 的程序都会被结束
# （包括 DeepSeek Harness、正在打字的程序），未保存的内容会丢失。

[CmdletBinding()]
param(
    [switch]$List
)

$ErrorActionPreference = 'Stop'

function Write-Step([string]$text) {
    Write-Host ""
    Write-Host "==> $text" -ForegroundColor Cyan
}

# 无论成功还是失败，都要把 Explorer 拉起来，避免脚本出错后任务栏消失。
function Restart-ExplorerIfNeeded {
    if ($script:explorerWasRunning) {
        Write-Step "重新启动资源管理器"
        Start-Process explorer.exe
        $script:explorerWasRunning = $false
    }
}

# 找出所有加载了指定 DLL 的进程。
# 与参考脚本的 Get-ProcessesUsingFile 相比有两处调整：
#   1) 用 tasklist 按"模块名"匹配，而不是按完整路径——本机上有
#      x64\Release\JyutIME.dll、Release\JyutIME.dll、JyutIME_old.dll
#      好几个副本，按名字匹配一网打尽，且跨 32/64 位都能查到；
#   2) 某些受保护进程读不到模块列表，忽略即可（tasklist 会跳过它们）。
function Get-ProcessesUsingModule([string]$dllName) {
    $result = @()
    $lines = & tasklist /m $dllName /fo list 2>$null
    $name = $null
    foreach ($line in $lines) {
        if ($line -match '^\s*Image Name:\s*(.+?)\s*$') {
            $name = $Matches[1]
        } elseif ($line -match '^\s*PID:\s*(\d+)\s*$' -and $name) {
            $result += [PSCustomObject]@{
                Name = $name
                Id   = [int]$Matches[1]
                Dll  = $dllName
            }
            $name = $null
        }
    }
    return $result
}

Write-Step "查找加载了 JyutIME.dll 的进程"
$holders = @(Get-ProcessesUsingModule 'JyutIME.dll')
$holders += @(Get-ProcessesUsingModule 'JyutIME_old.dll')
$holders = @($holders | Sort-Object Id -Unique)

if ($holders.Count -eq 0) {
    Write-Host "当前没有进程占用 JyutIME.dll。"
    exit 0
}

Write-Host "当前占用进程："
foreach ($h in $holders) {
    Write-Host ("  {0} (PID {1})  加载了 {2}" -f $h.Name, $h.Id, $h.Dll)
}

if ($List) {
    Write-Host ""
    Write-Host "（-List 模式：只列出，不结束任何进程）"
    exit 0
}

# ---- 结束进程：Explorer 先走，其余随后，最后统一重启 Explorer ----
$script:explorerWasRunning = $false
$failed = 0

try {
    # Explorer 是最常见的占用者；先结束它，脚本末尾再重启。
    $explorerHolders = @($holders | Where-Object { $_.Name -ieq 'explorer.exe' })
    $otherHolders    = @($holders | Where-Object { $_.Name -ine 'explorer.exe' })

    if ($explorerHolders.Count -gt 0) {
        Write-Step "重启资源管理器"
        foreach ($h in $explorerHolders) {
            try {
                Write-Host ("  结束 {0} (PID {1})" -f $h.Name, $h.Id)
                Stop-Process -Id $h.Id -Force -ErrorAction Stop
                $script:explorerWasRunning = $true
            } catch {
                Write-Host ("  无法结束 {0} (PID {1})：{2}" -f $h.Name, $h.Id,
                            $_.Exception.Message) -ForegroundColor Yellow
                $failed++
            }
        }
        Start-Sleep -Milliseconds 800
    }

    if ($otherHolders.Count -gt 0) {
        Write-Step "结束其他占用进程"
        foreach ($h in $otherHolders) {
            try {
                Write-Host ("  结束 {0} (PID {1})" -f $h.Name, $h.Id)
                Stop-Process -Id $h.Id -Force -ErrorAction Stop
            } catch {
                Write-Host ("  无法结束 {0} (PID {1})：{2}" -f $h.Name, $h.Id,
                            $_.Exception.Message) -ForegroundColor Yellow
                $failed++
            }
        }
        Start-Sleep -Milliseconds 500
    }
} finally {
    # 无论成功还是失败，都要把 Explorer 拉起来
    Restart-ExplorerIfNeeded
}

Write-Step "完成"
if ($failed -gt 0) {
    Write-Host "有 $failed 个进程未能结束（可能权限不足），DLL 可能仍被占用。" `
        -ForegroundColor Red
    Write-Host "可以以管理员身份重试，或手动关闭对应程序。"
    exit 1
}
Write-Host "占用 JyutIME.dll 的进程已全部结束，可以重新编译/替换 DLL 了。"
Write-Host "被结束的程序下次启动时会自动加载新版 DLL。"

exit 0
