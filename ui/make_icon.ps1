param([string]$OutIco, [string]$PreviewPng)
# Gera o icone do asmdbg (sol synthwave listrado + grade) em 16..256 px e grava um .ico com entradas PNG.
Add-Type -AssemblyName System.Drawing
function C([string]$hex, [int]$a = 255) { $v = [Convert]::ToInt32($hex, 16); [System.Drawing.Color]::FromArgb($a, ($v -shr 16) -band 255, ($v -shr 8) -band 255, $v -band 255) }

function Draw([int]$n) {
  $bmp = New-Object System.Drawing.Bitmap $n, $n, ([System.Drawing.Imaging.PixelFormat]::Format32bppArgb)
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.SmoothingMode = 'AntiAlias'; $g.PixelOffsetMode = 'HighQuality'; $g.Clear([System.Drawing.Color]::Transparent)
  $s = $n / 256.0
  # fundo: quadrado arredondado, roxo-escuro com brilho magenta no alto
  $r = [Math]::Max(2, 48 * $s); $d = 2 * $r; $w = $n - 1
  $p = New-Object System.Drawing.Drawing2D.GraphicsPath
  $p.AddArc(0, 0, $d, $d, 180, 90); $p.AddArc($w - $d, 0, $d, $d, 270, 90); $p.AddArc($w - $d, $w - $d, $d, $d, 0, 90); $p.AddArc(0, $w - $d, $d, $d, 90, 90); $p.CloseFigure()
  $bg = New-Object System.Drawing.Drawing2D.LinearGradientBrush ([System.Drawing.Rectangle]::new(0, 0, $n, $n)), (C '2a0b4a'), (C '0b0418'), 90.0
  $g.FillPath($bg, $p)
  $g.SetClip($p)
  # sol: metade de cima cheia, faixas cada vez mais grossas na de baixo
  $hy = 184 * $s
  $sz = 184 * $s; $sx = ($n - $sz) / 2; $sy = 34 * $s
  # brilho suave: muitos aneis bem transparentes (so acima do horizonte)
  $g.SetClip([System.Drawing.RectangleF]::new(0, 0, $n, $hy), 'Intersect')
  for ($k = 10; $k -ge 1; $k--) { $e = $k * 2.4 * $s; $gb = New-Object System.Drawing.SolidBrush (C 'ff3ea5' 9); $g.FillEllipse($gb, $sx - $e, $sy - $e, $sz + 2 * $e, $sz + 2 * $e) }
  $g.SetClip($p)
  # corpo: metade de cima cheia; embaixo, vaos cada vez mais largos ate afundar no horizonte
  $clip = New-Object System.Drawing.Region ([System.Drawing.RectangleF]::new($sx, $sy, $sz, $sz * 0.5))
  if ($n -ge 24) {
    $y = $sy + $sz * 0.5; $gap = 3 * $s; $band = 15 * $s
    while ($y -lt $hy) { $y += $gap; $clip.Union([System.Drawing.RectangleF]::new($sx, $y, $sz, $band)); $y += $band; $gap += 4 * $s; $band = [Math]::Max(5 * $s, $band - 3 * $s) }
  } else { $clip.Union([System.Drawing.RectangleF]::new($sx, $sy + $sz * 0.62, $sz, $sz)) }
  $clip.Intersect([System.Drawing.RectangleF]::new(0, 0, $n, $hy))
  $old = $g.Clip; $g.SetClip($clip, 'Intersect')
  $sun = New-Object System.Drawing.Drawing2D.LinearGradientBrush ([System.Drawing.RectangleF]::new($sx, $sy - 1, $sz, $sz + 2)), (C 'ffe14d'), (C 'ff3ea5'), 90.0
  $cb = New-Object System.Drawing.Drawing2D.ColorBlend 3
  $cb.Colors = @((C 'ffe14d'), (C 'ff8a3d'), (C 'ff3ea5')); $cb.Positions = @(0.0, 0.45, 1.0); $sun.InterpolationColors = $cb
  $g.FillEllipse($sun, $sx, $sy, $sz, $sz)
  $g.Clip = $old
  # chao: horizonte ciano e grade magenta em perspectiva
  if ($n -ge 32) {
    $pen = New-Object System.Drawing.Pen (C 'ff3ea5' 170), ([Math]::Max(1, 4 * $s))
    foreach ($t in 0.3, 0.72) { $yy = $hy + ($n - $hy) * $t; $g.DrawLine($pen, 0, $yy, $n, $yy) }
    $cx = $n / 2
    foreach ($k in -2..2) { $g.DrawLine($pen, $cx + $k * 30 * $s, $hy, $cx + $k * 100 * $s, $n) }
  }
  if ($n -ge 32) { foreach ($k in 3, 2) { $bp = New-Object System.Drawing.Pen (C '22e4ff' 40), ([Math]::Max(1, 5 * $k * $s)); $g.DrawLine($bp, 0, $hy, $n, $hy) } }
  $hp = New-Object System.Drawing.Pen (C '22e4ff'), ([Math]::Max(1, 5 * $s))
  $g.DrawLine($hp, 0, $hy, $n, $hy)
  $g.ResetClip()
  $edge = New-Object System.Drawing.Pen (C 'ff3ea5' 170), ([Math]::Max(1, 4 * $s))
  if ($n -ge 32) { $g.DrawPath($edge, $p) }
  $g.Dispose()
  return $bmp
}

$sizes = 16, 24, 32, 48, 64, 128, 256
$pngs = @()
foreach ($n in $sizes) {
  $b = Draw $n
  $ms = New-Object System.IO.MemoryStream
  $b.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
  if ($n -eq 256 -and $PreviewPng) { $b.Save($PreviewPng, [System.Drawing.Imaging.ImageFormat]::Png) }
  $pngs += , $ms.ToArray()
  $b.Dispose()
}
# ICO: cabecalho + diretorio + imagens PNG
$fs = [System.IO.File]::Create($OutIco)
$bw = New-Object System.IO.BinaryWriter $fs
$bw.Write([UInt16]0); $bw.Write([UInt16]1); $bw.Write([UInt16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
  $n = $sizes[$i]; $len = $pngs[$i].Length
  $bw.Write([byte]($n % 256)); $bw.Write([byte]($n % 256)); $bw.Write([byte]0); $bw.Write([byte]0)
  $bw.Write([UInt16]1); $bw.Write([UInt16]32); $bw.Write([UInt32]$len); $bw.Write([UInt32]$offset)
  $offset += $len
}
foreach ($d in $pngs) { $bw.Write($d) }
$bw.Close()
Write-Output "ok $OutIco"
