# fix_closers.ps1 — 确定性修复 stfs.h 结构体收尾行
#
# 已知损坏形态（已实测确认）：
#   每个结构体各有一行 `} STFS_ALIGN8 <name>_t;`，但被插到了结构体内部
#   的**第一个以 ';' 结尾的行之后**（通常是第一个字段）。
#   即：行数正确、归属正确、位置错误。
#
# 修复策略：
#   阶段 A 删除所有 `^\} STFS_ALIGN8 stfs_..._t;$` 行 → 得到干净骨架。
#   阶段 B 用花括号配对扫描骨架，在每个结构体真实结束行之后插入收尾行。
#   两个阶段都不使用启发式"终止行"，只依赖 '{' / '}' 计数。

$ErrorActionPreference = 'Stop'
$path = Join-Path $PSScriptRoot '..\stfs.h'
$lines = [System.IO.File]::ReadAllLines($path)

# ---------- 阶段 A：删除全部收尾行 ----------
$skeleton = New-Object 'System.Collections.Generic.List[string]'
$removed = 0
foreach ($ln in $lines) {
    if ($ln -match '^\} STFS_ALIGN8 stfs_[a-z0-9_]+_t;$') { $removed++; continue }
    $skeleton.Add($ln)
}

# ---------- 阶段 B：按括号配对补回收尾行 ----------
$result = New-Object 'System.Collections.Generic.List[string]'
$pendingName = $null
$depth = 0
$added = 0

foreach ($ln in $skeleton) {
    if ($ln -match '^typedef struct (stfs_[a-z0-9_]+) \{$') {
        $pendingName = $Matches[1]
        $depth = 0
    }

    $result.Add($ln)

    if ($pendingName) {
        $depth += ([regex]::Matches($ln, '\{')).Count
        $depth -= ([regex]::Matches($ln, '\}')).Count
        if ($depth -eq 0) {
            $result.Add(('} STFS_ALIGN8 ' + $pendingName + '_t;'))
            $pendingName = $null
            $added++
        }
    }
}

if ($pendingName) { throw "未闭合的结构体: $pendingName" }

[System.IO.File]::WriteAllLines($path, $result)
"阶段 A 删除收尾行: $removed"
"阶段 B 补回收尾行: $added"

# ---------- 自检 ----------
$text = [System.IO.File]::ReadAllText($path)
$nClose = ([regex]::Matches($text, '(?m)^\} STFS_ALIGN8 stfs_[a-z0-9_]+_t;$')).Count
$nOpen  = ([regex]::Matches($text, '(?m)^typedef struct stfs_[a-z0-9_]+ \{$')).Count
"自检: 结构体开头 $nOpen / 收尾 $nClose"
if ($nOpen -ne $nClose) { throw "开头与收尾数量不一致" }
