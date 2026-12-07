[CmdletBinding()]
param([ValidateRange(0,3)][int]$Scene = 0, [ValidateRange(-1,1)][int]$Thread = -1, [string[]]$Device = @())
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
$originalLayerPath = $env:VK_LAYER_PATH
$originalAddLayerPath = $env:VK_ADD_LAYER_PATH
try {
$env:VK_ADD_LAYER_PATH = (Resolve-Path -LiteralPath 'Tools/VulkanLayers32/bin').Path
$env:VK_LAYER_PATH = $env:VK_ADD_LAYER_PATH
$evidence = '.superpowers/sdd/2026-12-07-engine-refactor-batch15-vulkan-v3/task3-evidence'
New-Item -ItemType Directory -Path $evidence -Force | Out-Null

Add-Type -TypeDefinition @'
using System;
using System.IO;
public static class GBufferComparison {
    const int Pixels = 320 * 240;
    static float Half(ushort h) {
        int exponent = (h >> 10) & 31, fraction = h & 1023;
        double value = exponent == 0 ? fraction * Math.Pow(2, -24) :
            exponent == 31 ? (fraction == 0 ? double.PositiveInfinity : double.NaN) :
            (1024 + fraction) * Math.Pow(2, exponent - 25);
        return (float)(((h & 0x8000) != 0) ? -value : value);
    }
    static double Read(byte[] bytes, int offset, bool half) {
        return half ? Half(BitConverter.ToUInt16(bytes, offset)) : BitConverter.ToSingle(bytes, offset);
    }
    // Depth is a normalized linear camera distance; camera near=1, far=1000.
    static double LinearDepth(double depth) {
        const double near = 1.0, far = 1000.0;
        return (2 * near * far / (far + near - (2 * depth - 1) * (far - near))) / far;
    }
    static bool Boundary(byte[] reference, int p) {
        int x = p % 320, y = p / 320, offset = p * 8;
        uint id0 = BitConverter.ToUInt32(reference, offset), id1 = BitConverter.ToUInt32(reference, offset + 4);
        for (int dy = -1; dy <= 1; ++dy) for (int dx = -1; dx <= 1; ++dx) {
            int nx = x + dx, ny = y + dy;
            if (nx < 0 || nx >= 320 || ny < 0 || ny >= 240) continue;
            int neighbor = (ny * 320 + nx) * 8;
            if (id0 != BitConverter.ToUInt32(reference, neighbor) || id1 != BitConverter.ToUInt32(reference, neighbor + 4)) return true;
        }
        return false;
    }
    public static bool Compare(string reference, string candidate, int attachment, bool corrupt) {
        byte[] a = File.ReadAllBytes(reference), b = File.ReadAllBytes(candidate);
        int channels = attachment == 5 ? 2 : attachment == 8 ? 1 : 4;
        int component = attachment == 6 || attachment == 7 ? 2 : 4;
        if (a.Length != Pixels * channels * component || b.Length != a.Length)
            throw new InvalidDataException("attachment byte count mismatch: " + candidate);
        if (attachment == 5) {
            if (corrupt) {
                int interior = -1;
                for (int p = 0; p < Pixels; ++p) {
                    int offset = p * 8;
                    if (BitConverter.ToUInt32(a, offset) != 0 && !Boundary(a, p) &&
                        BitConverter.ToUInt32(a, offset) == BitConverter.ToUInt32(b, offset) &&
                        BitConverter.ToUInt32(a, offset + 4) == BitConverter.ToUInt32(b, offset + 4)) { interior = p; break; }
                }
                if (interior < 0) throw new InvalidDataException("negative control has no matching interior pixel");
                b[interior * 8] ^= 1;
                Console.WriteLine("  negative control interior pixel=({0},{1})", interior % 320, interior / 320);
            }
            int different = 0, outside = 0, covered = 0;
            for (int p = 0; p < Pixels; ++p) {
                int offset = p * 8;
                if (BitConverter.ToUInt32(a, offset) != 0) ++covered;
                if (BitConverter.ToUInt32(a, offset) != BitConverter.ToUInt32(b, offset) ||
                    BitConverter.ToUInt32(a, offset + 4) != BitConverter.ToUInt32(b, offset + 4)) {
                    ++different; if (!Boundary(a, p)) ++outside;
                }
            }
            Console.WriteLine("  {0}: integer differing pixels={1}/{2}, outside boundary={3}, covered={4}", Path.GetFileName(candidate), different, Pixels, outside, covered);
            return outside == 0 && different <= Pixels * .001 && covered > 0;
        }
        double[] sums = new double[channels]; int over = 0, depthCovered = 0;
        for (int p = 0; p < Pixels; ++p) {
            bool pixelOver = false;
            for (int c = 0; c < channels; ++c) {
                int offset = (p * channels + c) * component;
                double x = Read(a, offset, component == 2), y = Read(b, offset, component == 2);
                if (double.IsNaN(x) || double.IsInfinity(x) || double.IsNaN(y) || double.IsInfinity(y))
                    throw new InvalidDataException("non-finite attachment value: " + candidate);
                if (attachment == 8) { if (x < .99999) ++depthCovered; x = LinearDepth(x); y = LinearDepth(y); }
                double delta = Math.Abs(x - y); sums[c] += delta;
                if (delta > 8.0 / 255.0) pixelOver = true;
            }
            if (pixelOver) ++over;
        }
        bool ok = over <= Pixels * .001 && (attachment != 8 || depthCovered > 0);
        Console.Write("  {0}: mean=", Path.GetFileName(candidate));
        foreach (double sum in sums) { double mean = sum / Pixels; Console.Write(" {0:G7}", mean); ok &= mean <= .05 / 255.0; }
        Console.WriteLine(" over={0:P5} {1}", (double)over / Pixels, ok ? "PASS" : "FAIL");
        return ok;
    }
}
'@

function Invoke-Capture([string]$backend, [int]$scene, [int]$thread, [string]$device, [string]$destination) {
    New-Item -ItemType Directory -Path $destination -Force | Out-Null
    $argsForTest = @("--rhi=$backend", '--rhi-gbuffer-compare', "--scene=$scene", "--thread=$thread", "--output-dir=$destination")
    if ($device) { $argsForTest += "--device=$device" }
    $log = Join-Path $destination 'capture.log'
    $oldPreference = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & .\bin\Test.exe @argsForTest *> $log
    $exitCode = $LASTEXITCODE
    $ErrorActionPreference = $oldPreference
    $text = Get-Content -LiteralPath $log -Raw
    if ($exitCode -ne 0) { throw "capture failed: $log" }
    if ($text -match '(?m)^SKIP:') { Write-Host ($text | Select-String 'SKIP:').Line; return $false }
    if ($text -notmatch '\[RHI G-buffer comparison\] PASS') { throw "missing capture success: $log" }
    if ($backend -eq 'vulkan' -and $text -notmatch 'validation layer enabled') { throw "Vulkan validation unavailable: $log" }
    if ($backend -eq 'vulkan' -and $text -notmatch '\[RHI G-buffer comparison\] PASS validation=0(?:\s|$)') { throw "Vulkan validation message count is not zero: $log" }
    return $true
}

function Test-ValidationNegative([string]$device) {
$emptyLayerPath = Join-Path $evidence 'empty-validation-layer-path'
New-Item -ItemType Directory -Path $emptyLayerPath -Force | Out-Null
$previousLayerPath = $env:VK_LAYER_PATH
$previousAddLayerPath = $env:VK_ADD_LAYER_PATH
$validationNegativePassed = $false
try {
    $env:VK_LAYER_PATH = (Resolve-Path -LiteralPath $emptyLayerPath).Path
    $env:VK_ADD_LAYER_PATH = $env:VK_LAYER_PATH
    try {
        $null = Invoke-Capture 'vulkan' 1 0 $device (Join-Path $evidence 'validation-negative')
    } catch {
        if ($_.Exception.Message -notmatch '^Vulkan validation unavailable:') { throw }
        $validationNegativePassed = $true
    }
} finally {
    $env:VK_LAYER_PATH = $previousLayerPath
    $env:VK_ADD_LAYER_PATH = $previousAddLayerPath
}
if (!$validationNegativePassed) { throw 'validation-layer negative control did not reject the capture' }
Write-Host 'validation-layer negative control PASS'
}

$negativeDone = $false
$validationNegativeDone = $false
$threads = if ($Thread -eq -1) { @(0, 1) } else { @($Thread) }
$scenes = if ($Scene -eq 0) { @(1, 2, 3) } else { @($Scene) }
$devices = if ($Device) { @($Device) } else { @('NVIDIA', 'AMD') }
foreach ($thread in $threads) {
    foreach ($scene in $scenes) {
        $reference = Join-Path $evidence "gl-s${scene}-t${thread}"
        if (!(Invoke-Capture 'gl' $scene $thread '' $reference)) { throw 'OpenGL capture skipped' }
        foreach ($device in $devices) {
            $candidate = Join-Path $evidence "vk-$device-s${scene}-t${thread}"
            if (!(Invoke-Capture 'vulkan' $scene $thread $device $candidate)) { continue }
            if (!$validationNegativeDone) { Test-ValidationNegative $device; $validationNegativeDone = $true }
            for ($a = 0; $a -lt 9; ++$a) {
                $name = if ($a -eq 8) { 'depth.bin' } else { "gbuffer$a.bin" }
                if (![GBufferComparison]::Compare((Join-Path $reference $name), (Join-Path $candidate $name), $a, $false)) { throw "comparison failed: $candidate/$name" }
            }
            if (!$negativeDone -and $scene -eq 1) {
                if ([GBufferComparison]::Compare((Join-Path $reference 'gbuffer5.bin'), (Join-Path $candidate 'gbuffer5.bin'), 5, $true)) { throw 'negative control did not fail' }
                Write-Host 'one-pixel negative control PASS'
                $negativeDone = $true
            }
        }
    }
}
if (!$negativeDone) { Write-Host 'SKIP: no eligible Vulkan scene for negative control' }
if (!$validationNegativeDone) { Write-Host 'SKIP: validation-layer negative control (all requested Vulkan devices unavailable)' }
} finally {
    $env:VK_LAYER_PATH = $originalLayerPath
    $env:VK_ADD_LAYER_PATH = $originalAddLayerPath
}
