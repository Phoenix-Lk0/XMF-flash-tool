<#
.SYNOPSIS
    Mount the volume that contains this script as drive X:.

.DESCRIPTION
    Copy this folder to the root of a USB drive. Run MountX.cmd (recommended)
    or run this .ps1 as Administrator. The script identifies its own volume,
    so it does not depend on a volume label or a fixed current drive letter.

.NOTES
    - Windows 8 / Server 2012 or newer (Storage module, Set-Partition).
    - X: must be free; the script refuses to move another volume.
    - Changing the letter is persistent on this PC, but is not portable:
      run this script once on every new PC.
#>

[CmdletBinding()]
param(
    [ValidatePattern('^[A-Za-z]$')]
    [string]$Letter = 'X'
)

$ErrorActionPreference = 'Stop'
$Letter = $Letter.ToUpperInvariant()

function Test-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Restart-Elevated {
    $quotedScript = '"' + $PSCommandPath + '"'
    $arguments = "-NoProfile -ExecutionPolicy Bypass -File $quotedScript -Letter $Letter"
    Start-Process -FilePath 'powershell.exe' -Verb RunAs -ArgumentList $arguments
}

function Pause-BeforeExit {
    try {
        Read-Host '按 Enter 退出' | Out-Null
    } catch {
        Start-Sleep -Seconds 3
    }
}

try {
    if (-not (Test-Administrator)) {
        Write-Host '需要管理员权限，正在申请 UAC 提权...' -ForegroundColor Yellow
        Restart-Elevated
        exit 0
    }

    if ([string]::IsNullOrWhiteSpace($PSScriptRoot)) {
        throw '无法确定脚本所在目录。请从 U 盘运行本脚本。'
    }

    $root = [IO.Path]::GetPathRoot($PSScriptRoot)
    if ([string]::IsNullOrWhiteSpace($root)) {
        throw '无法确定脚本所在卷。请从 U 盘运行本脚本。'
    }

    $currentLetter = $root.TrimEnd('\').TrimEnd(':').ToUpperInvariant()
    if ($currentLetter -notmatch '^[A-Z]$') {
        throw "脚本不在本地卷上：$root"
    }

    Write-Host "脚本所在卷：$currentLetter`:  ($root)"

    if ($currentLetter -eq $Letter) {
        Write-Host "当前已经是 $Letter 盘，无需修改。" -ForegroundColor Green
        Pause-BeforeExit
        exit 0
    }

    $currentVolume = Get-Volume -DriveLetter $currentLetter -ErrorAction Stop
    Write-Host "卷标：$($currentVolume.FileSystemLabel)"
    Write-Host "文件系统：$($currentVolume.FileSystemType)"
    Write-Host "类型：$($currentVolume.DriveType)"

    $occupied = Get-Volume -DriveLetter $Letter -ErrorAction SilentlyContinue
    if ($occupied) {
        throw "$Letter 盘已被占用：卷标 [$($occupied.FileSystemLabel)]，类型 $($occupied.DriveType)。请先释放 $Letter 盘。"
    }

    $partition = Get-Partition -DriveLetter $currentLetter -ErrorAction Stop

    Write-Host "正在将 $currentLetter`: 改为 $Letter`: ..." -ForegroundColor Cyan
    Set-Partition -DiskNumber $partition.DiskNumber `
                  -PartitionNumber $partition.PartitionNumber `
                  -NewDriveLetter $Letter `
                  -ErrorAction Stop

    $verify = Get-Volume -DriveLetter $Letter -ErrorAction Stop
    Write-Host "完成：$Letter`:  $($verify.FileSystemLabel)" -ForegroundColor Green
    Write-Host "这个盘符只在这台电脑生效；换电脑后重新运行本脚本即可。"
    Pause-BeforeExit
    exit 0
} catch {
    Write-Host ''
    Write-Host "失败：$($_.Exception.Message)" -ForegroundColor Red
    Write-Host ''
    Write-Host '排查：'
    Write-Host '  1. 确认是从 U 盘运行本脚本'
    Write-Host '  2. 确认 X 盘没有被光驱、网络盘或其他分区占用'
    Write-Host '  3. 确认 U 盘没有写保护'
    Write-Host '  4. 关闭正在占用 U 盘的程序后重试'
    Pause-BeforeExit
    exit 1
}
