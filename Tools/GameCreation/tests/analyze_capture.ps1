#requires -Version 7.2
[CmdletBinding()]
param([Parameter(Mandatory)][string] $capture, [Parameter(Mandatory)][string] $output)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
$bitmap = [System.Drawing.Bitmap]::new((Resolve-Path -LiteralPath $capture).Path)
try {
    $values = [System.Collections.Generic.List[double]]::new()
    $dark = 0
    $bright = 0
    $sum = 0.0
    for ($y = 0; $y -lt $bitmap.Height; $y += 4) {
        for ($x = 0; $x -lt $bitmap.Width; $x += 4) {
            $pixel = $bitmap.GetPixel($x, $y)
            $luma = 0.2126 * $pixel.R + 0.7152 * $pixel.G + 0.0722 * $pixel.B
            $values.Add($luma)
            $sum += $luma
            if ($luma -lt 32) { $dark++ }
            if ($luma -gt 245) { $bright++ }
        }
    }
    $values.Sort()
    $result = @{
        capture = (Resolve-Path -LiteralPath $capture).Path
        sha256 = (Get-FileHash -LiteralPath $capture -Algorithm SHA256).Hash
        width = $bitmap.Width
        height = $bitmap.Height
        sample_stride = 4
        samples = $values.Count
        mean_luma = $sum / $values.Count
        p50_luma = $values[[int][Math]::Floor(($values.Count - 1) * 0.50)]
        p95_luma = $values[[int][Math]::Floor(($values.Count - 1) * 0.95)]
        dark_fraction = $dark / $values.Count
        bright_fraction = $bright / $values.Count
        interpretation = 'PNG output space samples; visual review is required separately'
    }
    $stream = [IO.File]::Open($output, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes(($result | ConvertTo-Json))
        $stream.Write($bytes, 0, $bytes.Length)
    } finally { $stream.Dispose() }
} finally { $bitmap.Dispose() }
