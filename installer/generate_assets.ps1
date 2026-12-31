Add-Type -AssemblyName System.Drawing

function New-RoundedRectPath([float]$x, [float]$y, [float]$w, [float]$h, [float]$r) {
    $path = New-Object System.Drawing.Drawing2D.GraphicsPath
    $d = $r * 2
    $path.AddArc($x, $y, $d, $d, 180, 90)
    $path.AddArc($x + $w - $d, $y, $d, $d, 270, 90)
    $path.AddArc($x + $w - $d, $y + $h - $d, $d, $d, 0, 90)
    $path.AddArc($x, $y + $h - $d, $d, $d, 90, 90)
    $path.CloseFigure()
    return $path
}

$bgTop = [System.Drawing.Color]::FromArgb(11, 16, 27)
$bgBot = [System.Drawing.Color]::FromArgb(18, 25, 43)
$cardBg = [System.Drawing.Color]::FromArgb(22, 30, 48)
$cyan = [System.Drawing.Color]::FromArgb(14, 165, 233)
$cyanLight = [System.Drawing.Color]::FromArgb(56, 189, 248)
$cyanGlow = [System.Drawing.Color]::FromArgb(55, 14, 165, 233)
$borderCol = [System.Drawing.Color]::FromArgb(95, 56, 189, 248)
$pillBg = [System.Drawing.Color]::FromArgb(40, 14, 165, 233)
$white = [System.Drawing.Color]::FromArgb(248, 250, 252)
$muted = [System.Drawing.Color]::FromArgb(148, 163, 184)
$dividerCol = [System.Drawing.Color]::FromArgb(45, 148, 163, 184)

$bw = 328
$bh = 628
$banner = New-Object System.Drawing.Bitmap $bw, $bh, ([System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$g = [System.Drawing.Graphics]::FromImage($banner)
$g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
$g.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::ClearTypeGridFit

$bgRect = New-Object System.Drawing.Rectangle 0, 0, $bw, $bh
$bgBrush = New-Object System.Drawing.Drawing2D.LinearGradientBrush $bgRect, $bgTop, $bgBot, 105
$g.FillRectangle($bgBrush, $bgRect)
$bgBrush.Dispose()

$glowBrush = New-Object System.Drawing.SolidBrush $cyanGlow
$g.FillEllipse($glowBrush, 34, 48, 260, 260)
$glowBrush.Dispose()

$cardPath = New-RoundedRectPath 18 18 ($bw - 36) ($bh - 36) 24
$cardBrush = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(180, 19, 27, 46))
$g.FillPath($cardBrush, $cardPath)
$cardPen = New-Object System.Drawing.Pen $borderCol, 2
$g.DrawPath($cardPen, $cardPath)
$cardBrush.Dispose()
$cardPen.Dispose()
$cardPath.Dispose()

$topBarPath = New-RoundedRectPath 56 36 ($bw - 112) 4 2
$topBarBrush = New-Object System.Drawing.SolidBrush $cyan
$g.FillPath($topBarBrush, $topBarPath)
$topBarBrush.Dispose()
$topBarPath.Dispose()

$iconSize = 164
$ix = [int](($bw - $iconSize) / 2)
$iy = 82
$haloPen = New-Object System.Drawing.Pen $cyan, 3
$g.DrawEllipse($haloPen, ($ix - 6), ($iy - 6), ($iconSize + 12), ($iconSize + 12))
$haloPen.Dispose()

if (Test-Path "resources\icon.png") {
    $clipPath = New-Object System.Drawing.Drawing2D.GraphicsPath
    $clipPath.AddEllipse($ix, $iy, $iconSize, $iconSize)
    $state = $g.Save()
    $g.SetClip($clipPath)
    $iconImg = [System.Drawing.Image]::FromFile("resources\icon.png")
    $g.DrawImage($iconImg, $ix, $iy, $iconSize, $iconSize)
    $iconImg.Dispose()
    $g.Restore($state)
    $clipPath.Dispose()
}

$titleFont = [System.Drawing.Font]::new("Segoe UI", [single]25.0, [System.Drawing.FontStyle]::Bold)
$subFont = [System.Drawing.Font]::new("Segoe UI", [single]10.5, [System.Drawing.FontStyle]::Regular)
$pillFont = [System.Drawing.Font]::new("Segoe UI", [single]9.0, [System.Drawing.FontStyle]::Bold)
$footFont = [System.Drawing.Font]::new("Segoe UI", [single]9.5, [System.Drawing.FontStyle]::Regular)

$whiteBrush = New-Object System.Drawing.SolidBrush $white
$cyanBrush = New-Object System.Drawing.SolidBrush $cyanLight
$mutedBrush = New-Object System.Drawing.SolidBrush $muted
$fmt = New-Object System.Drawing.StringFormat
$fmt.Alignment = [System.Drawing.StringAlignment]::Center
$fmt.LineAlignment = [System.Drawing.StringAlignment]::Center

$g.DrawString("LifeScreen", $titleFont, $whiteBrush, [System.Drawing.RectangleF]::new(24, 276, ($bw - 48), 44), $fmt)
$g.DrawString("Screen • Game • Stream", $subFont, $mutedBrush, [System.Drawing.RectangleF]::new(24, 322, ($bw - 48), 26), $fmt)

$pillPath = New-RoundedRectPath 74 366 ($bw - 148) 32 16
$pillBrush = New-Object System.Drawing.SolidBrush $pillBg
$g.FillPath($pillBrush, $pillPath)
$pillPen = New-Object System.Drawing.Pen $borderCol, 1.5
$g.DrawPath($pillPen, $pillPath)
$g.DrawString("v0.1.5 • Blood Engine", $pillFont, $cyanBrush, [System.Drawing.RectangleF]::new(74, 366, ($bw - 148), 32), $fmt)
$pillBrush.Dispose()
$pillPen.Dispose()
$pillPath.Dispose()

$divPen = New-Object System.Drawing.Pen $dividerCol, 1.5
$g.DrawLine($divPen, 52, 434, ($bw - 52), 434)
$divPen.Dispose()

$g.DrawString("Zero-Copy GPU Capture", $subFont, $whiteBrush, [System.Drawing.RectangleF]::new(28, 456, ($bw - 56), 24), $fmt)
$g.DrawString("DXGI • WGC • Game Hook", $footFont, $mutedBrush, [System.Drawing.RectangleF]::new(28, 482, ($bw - 56), 22), $fmt)
$g.DrawString("18 Languages • AI Audio", $footFont, $mutedBrush, [System.Drawing.RectangleF]::new(28, 506, ($bw - 56), 22), $fmt)

$g.DrawString("Baneronetwo (BANSAFAn)", $pillFont, $cyanBrush, [System.Drawing.RectangleF]::new(28, 558, ($bw - 56), 24), $fmt)

$banner.Save("resources\installer_banner.bmp", [System.Drawing.Imaging.ImageFormat]::Bmp)

$titleFont.Dispose()
$subFont.Dispose()
$pillFont.Dispose()
$footFont.Dispose()
$whiteBrush.Dispose()
$cyanBrush.Dispose()
$mutedBrush.Dispose()
$fmt.Dispose()
$g.Dispose()
$banner.Dispose()

$sw = 110
$sh = 110
$small = New-Object System.Drawing.Bitmap $sw, $sh, ([System.Drawing.Imaging.PixelFormat]::Format24bppRgb)
$g2 = [System.Drawing.Graphics]::FromImage($small)
$g2.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
$g2.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
$g2.Clear([System.Drawing.Color]::FromArgb(19, 27, 46))

$sPath = New-Object System.Drawing.Drawing2D.GraphicsPath
$sPath.AddEllipse(8, 8, ($sw - 16), ($sh - 16))
$sBrush = New-Object System.Drawing.SolidBrush $bgBot
$g2.FillPath($sBrush, $sPath)
if (Test-Path "resources\icon.png") {
    $st2 = $g2.Save()
    $g2.SetClip($sPath)
    $iconImg2 = [System.Drawing.Image]::FromFile("resources\icon.png")
    $g2.DrawImage($iconImg2, 6, 6, ($sw - 12), ($sh - 12))
    $iconImg2.Dispose()
    $g2.Restore($st2)
}
$sPen = New-Object System.Drawing.Pen $cyan, 3
$g2.DrawEllipse($sPen, 8, 8, ($sw - 16), ($sh - 16))
$sBrush.Dispose()
$sPen.Dispose()
$sPath.Dispose()

$small.Save("resources\installer_small.bmp", [System.Drawing.Imaging.ImageFormat]::Bmp)
$g2.Dispose()
$small.Dispose()

Write-Host "Installer assets generated successfully."
