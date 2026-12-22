# 6x8 字体主机自查脚本：解析 Core/Src/oled.c 中 g_font 的 5 字节字形（列优先，
# bit0 = 顶部像素），渲染成 "#"/"." 字符画，并做结构断言。
# 用法：pwsh -File tools/font_preview.ps1 [-Chars "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ :/.-=%"]
param(
  [string]$Chars = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ :/.-=%",
  [string]$Source = (Join-Path $PSScriptRoot "..\Core\Src\oled.c")
)

$text = [System.IO.File]::ReadAllText($Source)

# 1) 结构断言：g_font 必须声明为 static const uint8_t g_font[...]
if ($text -notmatch 'static\s+const\s+uint8_t\s+g_font\s*\[') {
  Write-Error "未找到 static const uint8_t g_font 声明"; exit 1
}

# 2) 按行解析字形表：从 g_font 声明行开始，直到独立成行的 "};"
$lines = $text -split "`n"
$inFont = $false
$bytes = [System.Collections.Generic.List[int]]::new()
$rows = 0
$started = $false
foreach ($raw in $lines) {
  $line = $raw.TrimEnd("`r")
  if (-not $started) {
    if ($line -match 'static\s+const\s+uint8_t\s+g_font\s*\[') { $started = $true; $inFont = $true }
    continue
  }
  if ($inFont) {
    if ($line.Trim() -eq '};') { break }
    if ($line -match '^\s*\{\s*0x') {
      # 保底：从整行提取 0xNN 字节（每行 5 个；行尾注释不含 0xNNU 以免误计）
      $vals = [System.Collections.Generic.List[int]]::new()
      $k = 0
      while ($k -lt $line.Length) {
        if (($line[$k] -eq '0') -and (($k + 4) -lt $line.Length) -and ($line[$k + 1] -eq 'x') -and ($line[$k + 4] -eq 'U')) {
          $vals.Add([Convert]::ToInt32($line.Substring($k + 2, 2), 16))
          $k += 5
          continue
        }
        $k++
      }
      if ($vals.Count -ne 5) { Write-Error "第 $rows 行字形字节数=$($vals.Count)，期望 5: $line"; exit 1 }
      $bytes.AddRange($vals)
      $rows++
    }
  }
}
if ($rows -ne 64) { Write-Error "字形行数=$rows，期望 64"; exit 1 }
if ($bytes.Count -ne 320) { Write-Error "字形字节数=$($bytes.Count)，期望 320 (64x5)"; exit 1 }

function Get-Glyph([char]$c) {
  $u = [int]$c
  if (($u -ge 0x61) -and ($u -le 0x7A)) { $u -= 0x20 }   # 小写转大写
  $idx = 0x40 - 0x20   # 非法字符 -> '@'
  if (($u -ge 0x20) -and ($u -le 0x5F)) { $idx = $u - 0x20 }
  $g = New-Object int[] 5
  for ($q = 0; $q -lt 5; $q++) { $g[$q] = $bytes[$idx * 5 + $q] }
  return $g
}

# 每行 8 像素高；列优先渲染：第 y 行第 x 列 = (col[x] >> y) & 1，第 6 列为 1 列间隔(空)
function Show-Strip([string]$str) {
  $out = ""
  for ($y = 0; $y -lt 8; $y++) {
    $s = ""
    foreach ($ch in $str.ToCharArray()) {
      $g = Get-Glyph $ch
      for ($x = 0; $x -lt 6; $x++) {
        if ($x -eq 5) {
          $s += " "
        } elseif ((($g[$x] -shr $y) -band 1) -ne 0) {
          $s += "#"
        } else {
          $s += "."
        }
      }
    }
    $out += $s + "`n"
  }
  return $out
}

Write-Host ("--- 主字符集（按顺序: " + $Chars + "） ---")
Write-Host (Show-Strip $Chars)
$extra = "[\]^_@?"
Write-Host ("--- 补充标点（按顺序: " + $extra + "） ---")
Write-Host (Show-Strip $extra)

# 带标签的字形画廊：每个字形 6 列宽（5 列字形 + 1 列间隔），上方为字符标签
Write-Host "--- 带标签对照（空格用 SP 标注） ---"
$gallery = $Chars
$label = ""
foreach ($ch in $gallery.ToCharArray()) {
  $t = [string]$ch
  if ($t -eq ' ') { $t = 'SP' }
  $label += $t.PadRight(6, ' ')
}
Write-Host $label
$rows8 = (Show-Strip $gallery) -split "`n"
for ($y = 0; $y -lt 8; $y++) { Write-Host $rows8[$y] }

# 结构断言：5x7 字形只占 bit0..bit6，bit7 必须为 0；空格全零；关键标点位置检查
$bad = @()
for ($kk = 0; $kk -lt 64; $kk++) {
  for ($q = 0; $q -lt 5; $q++) {
    if (($bytes[$kk * 5 + $q] -band 0x80) -ne 0) { $bad += "0x$(($kk + 0x20).ToString('X2')) 超出 8 行高" }
  }
}
$sp = Get-Glyph ' '; $spSum = 0; foreach ($v in $sp) { $spSum += $v }
if ($spSum -ne 0) { $bad += "空格非空" }
$dash = Get-Glyph '-'
if (($dash[0] -ne 4) -or ($dash[4] -ne 4)) { $bad += "'-' 字形疑似错误" }
$dot = Get-Glyph '.'
if (($dot[2] -ne 0x30) -or (($dot[0] + $dot[1] + $dot[3] + $dot[4]) -ne 0)) { $bad += "'.' 字形疑似错误" }
$colon = Get-Glyph ':'
if (($colon[2] -ne 0x36) -or (($colon[0] + $colon[1] + $colon[3] + $colon[4]) -ne 0)) { $bad += "':' 字形疑似错误" }
$eq = Get-Glyph '='
if (($eq[0] -ne 0x14) -or ($eq[4] -ne 0x14)) { $bad += "'=' 字形疑似错误" }
$pct = Get-Glyph '%'
if (($pct[0] -ne 0x12) -or ($pct[4] -ne 0x13)) { $bad += "'%' 字形疑似错误" }

if ($bad.Count -gt 0) { Write-Host ("FAIL: " + ($bad -join "; ")); exit 1 }
Write-Host "OK: 64 字形结构检查通过（5x7 + 1 列间隔），渲染字符数=$($Chars.Length)"
