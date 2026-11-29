<#
  launcher_icon.ps1 - the launcher's icon from the game's own title image (the "PGR" picture the console shows for the
  game: image 0x8000 in the title's resource database, XDBF, inside the decrypted executable).

      powershell -ExecutionPolicy Bypass -File tools\launcher_icon.ps1 [-Image out\pgr3_base.bin] [-Out out\launcher-icon]

  Writes title.png (the 64x64 picture as it is) and pgr3.ico (16-64 px) to -Out. The launcher's build
  (launcher/PGR3Launcher/PGR3Launcher.csproj) runs this when the icon is missing and the decrypted executable exists,
  and uses the files when they are there (exe and window icon, the page's header). They are game data: out\ is
  gitignored, never commit them. Without them the launcher keeps its plain "P3" mark.
#>
param(
  [string]$Image = (Join-Path (Split-Path -Parent $PSScriptRoot) "out\pgr3_base.bin"),
  [string]$Out = (Join-Path (Split-Path -Parent $PSScriptRoot) "out\launcher-icon")
)
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

if (-not (Test-Path $Image)) { throw "No decrypted executable at $Image (tools\xexhdr.py / xexdump make it from default.xex)." }
$bytes = [IO.File]::ReadAllBytes($Image)
$text = [Text.Encoding]::GetEncoding(28591).GetString($bytes) # one char per byte, for the search
function U16([int]$at) { ([int]$bytes[$at] -shl 8) -bor $bytes[$at + 1] }
function U32([int]$at) { [uint32](([uint32]$bytes[$at] -shl 24) -bor ([uint32]$bytes[$at + 1] -shl 16) -bor ([uint32]$bytes[$at + 2] -shl 8) -bor $bytes[$at + 3]) }

# XDBF: magic, version 0x10000, entry table size and count, free table size and count; 18-byte entries (namespace u16,
# id u64, offset u32, size u32); the data after both tables. Namespace 2 = images; 0x8000 = the title's image.
$png = $null
for ($at = $text.IndexOf("XDBF", [StringComparison]::Ordinal); $at -ge 0 -and -not $png; $at = $text.IndexOf("XDBF", $at + 4, [StringComparison]::Ordinal)) {
  if ((U32 ($at + 4)) -ne 0x10000) { continue }
  $tableLen = U32 ($at + 8); $used = U32 ($at + 12); $freeLen = U32 ($at + 16)
  if ($tableLen -gt 4096 -or $used -gt $tableLen) { continue }
  $entries = $at + 24
  $data = $entries + $tableLen * 18 + $freeLen * 8
  for ($i = 0; $i -lt $used; $i++) {
    $e = $entries + $i * 18
    $idHigh = U32 ($e + 2); $idLow = U32 ($e + 6)
    if ((U16 $e) -eq 2 -and $idHigh -eq 0 -and $idLow -eq 0x8000) {
      $start = $data + (U32 ($e + 10)); $size = U32 ($e + 14)
      $png = New-Object byte[] $size
      [Array]::Copy($bytes, $start, $png, 0, $size)
      break
    }
  }
}
if (-not $png -or $png[0] -ne 0x89 -or $png[1] -ne 0x50) { throw "No title image (XDBF image 0x8000) found in $Image." }

New-Item -ItemType Directory -Force $Out | Out-Null
[IO.File]::WriteAllBytes((Join-Path $Out "title.png"), $png)

# pgr3.ico: PNG entries (Windows Vista and later), each size scaled from the 64x64 picture.
$source = [System.Drawing.Image]::FromStream((New-Object IO.MemoryStream(, $png)))
$sizes = 16, 20, 24, 32, 40, 48, 64
$images = foreach ($s in $sizes) {
  $bmp = New-Object System.Drawing.Bitmap $s, $s
  $g = [System.Drawing.Graphics]::FromImage($bmp)
  $g.InterpolationMode = "HighQualityBicubic"; $g.PixelOffsetMode = "HighQuality"; $g.SmoothingMode = "HighQuality"
  $g.DrawImage($source, 0, 0, $s, $s)
  $g.Dispose()
  $ms = New-Object IO.MemoryStream
  $bmp.Save($ms, [System.Drawing.Imaging.ImageFormat]::Png)
  $bmp.Dispose()
  , $ms.ToArray()
}
$source.Dispose()
$ico = New-Object IO.MemoryStream
$w = New-Object IO.BinaryWriter($ico)
$w.Write([uint16]0); $w.Write([uint16]1); $w.Write([uint16]$sizes.Count)
$offset = 6 + 16 * $sizes.Count
for ($i = 0; $i -lt $sizes.Count; $i++) {
  $w.Write([byte]($sizes[$i] % 256)); $w.Write([byte]($sizes[$i] % 256)); $w.Write([byte]0); $w.Write([byte]0)
  $w.Write([uint16]1); $w.Write([uint16]32); $w.Write([uint32]$images[$i].Length); $w.Write([uint32]$offset)
  $offset += $images[$i].Length
}
foreach ($img in $images) { $w.Write($img) }
$w.Flush()
[IO.File]::WriteAllBytes((Join-Path $Out "pgr3.ico"), $ico.ToArray())
"launcher icon: $(Join-Path $Out 'title.png'), $(Join-Path $Out 'pgr3.ico')"
