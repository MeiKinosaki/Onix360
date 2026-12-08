param(
  [Parameter(Mandatory=$true)]
  [string]$OutputPath
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

# DestroyIcon is exported by user32.dll; it is not a method on
# System.Runtime.InteropServices.Marshal.
if (-not ("Onix360IconNative" -as [type])) {
  Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

public static class Onix360IconNative
{
    [DllImport("user32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    public static extern bool DestroyIcon(IntPtr hIcon);
}
"@
}

$bitmap = New-Object System.Drawing.Bitmap 256, 256
$graphics = $null
$background = $null
$green = $null
$white = $null
$icon = $null
$file = $null
$handle = [IntPtr]::Zero

try {
  $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
  $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
  $graphics.Clear([System.Drawing.Color]::FromArgb(18, 28, 42))

  $background = New-Object System.Drawing.SolidBrush ([System.Drawing.Color]::FromArgb(18, 28, 42))
  $green = New-Object System.Drawing.Pen ([System.Drawing.Color]::FromArgb(16, 185, 95)), 16
  $white = New-Object System.Drawing.Pen ([System.Drawing.Color]::White), 19
  $graphics.FillEllipse($background, 18, 18, 220, 220)
  $graphics.DrawEllipse($green, 26, 26, 204, 204)

  # Stylized Xbox X mark, drawn as two curved strokes.
  $graphics.DrawArc($white, 70, 65, 116, 118, 205, 130)
  $graphics.DrawArc($white, 70, 65, 116, 118, 25, 130)

  $directory = Split-Path -Parent $OutputPath
  if ($directory -and !(Test-Path $directory)) {
    New-Item -ItemType Directory -Force -Path $directory | Out-Null
  }

  $handle = $bitmap.GetHicon()
  $icon = [System.Drawing.Icon]::FromHandle($handle)
  $file = [System.IO.File]::Open($OutputPath, [System.IO.FileMode]::Create)
  $icon.Save($file)
}
finally {
  if ($file) { $file.Dispose() }
  if ($icon) { $icon.Dispose() }
  if ($handle -ne [IntPtr]::Zero) {
    if (-not [Onix360IconNative]::DestroyIcon($handle)) {
      $lastError = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
      Write-Warning "DestroyIcon failed with Win32 error $lastError."
    }
  }
  if ($white) { $white.Dispose() }
  if ($green) { $green.Dispose() }
  if ($background) { $background.Dispose() }
  if ($graphics) { $graphics.Dispose() }
  $bitmap.Dispose()
}

if (!(Test-Path $OutputPath) -or (Get-Item $OutputPath).Length -lt 100) {
  throw "The Onix360 icon could not be generated."
}
