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
    // Match the synthetic material in RunRHIGBufferCompare. These channels
    // have different physical encodings and are checked in each capture.
    public static void CheckMaterial(string directory, bool vulkan) {
        const float metal = .35f, specular = .5f, roughness = .3f, ao = .7f, micro = .42f;
        float[] baseColor = {.6f, .3f, .15f};
        float[] kd = new float[3], ks = new float[3];
        for (int c = 0; c < 3; ++c) {
            kd[c] = baseColor[c] * (1 - metal);
            ks[c] = .08f * specular * (1 - metal) + baseColor[c] * metal;
        }
        float[][] expected = new float[8][];
        expected[1] = new float[]{vulkan ? ao : kd[0] * ao};
        expected[2] = new float[]{vulkan ? micro : kd[1] * ao};
        expected[3] = vulkan ? new float[]{baseColor[0],baseColor[1],baseColor[2],roughness} :
            new float[]{kd[0],kd[1],kd[2],2 / (roughness * roughness) - 2};
        expected[4] = vulkan ? new float[]{metal,specular,0,0} :
            new float[]{ks[0]*micro,ks[1]*micro,ks[2]*micro,ks[0]*(1-roughness)*(1-roughness)};
        expected[7] = new float[]{vulkan ? 0 : kd[2] * ao};
        byte[] ids = File.ReadAllBytes(Path.Combine(directory, "gbuffer5.bin"));
        foreach (int slot in new int[]{1,2,3,4,7}) {
            byte[] bytes = File.ReadAllBytes(Path.Combine(directory, "gbuffer" + slot + ".bin"));
            int component = slot == 7 ? 2 : 4;
            int firstChannel = expected[slot].Length == 1 ? 3 : 0;
            int covered = 0;
            for (int p = 0; p < Pixels; ++p) {
                if (BitConverter.ToUInt32(ids, p * 8) == 0) continue;
                ++covered;
                for (int c = firstChannel; c < 4; ++c) {
                    double got = Read(bytes, (p * 4 + c) * component, component == 2);
                    float want = expected[slot][c-firstChannel];
                    if (!(Math.Abs(got - want) <= .0002))
                        throw new InvalidDataException(directory + ": material slot " + slot + " channel " + c + " got " + got + ", expected " + want);
                }
            }
            if (covered == 0) throw new InvalidDataException(directory + ": material probe has no covered pixels");
        }
        Console.WriteLine("  {0}: packed {1} material channels PASS", directory, vulkan ? "PBR" : "Phong");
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
                if (c == 3 && (attachment == 1 || attachment == 2 || attachment == 3 || attachment == 7)) continue;
                // Convert Vulkan's covered base color to diffuse for the cross-backend RGB comparison.
                if (attachment == 3 && Read(b, (p * 4 + 3) * component, false) != 0) y *= 1 - .35f;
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
        [GBufferComparison]::CheckMaterial($reference, $false)
        foreach ($device in $devices) {
            $candidate = Join-Path $evidence "vk-$device-s${scene}-t${thread}"
            if (!(Invoke-Capture 'vulkan' $scene $thread $device $candidate)) { continue }
            if (!$validationNegativeDone) { Test-ValidationNegative $device; $validationNegativeDone = $true }
            [GBufferComparison]::CheckMaterial($candidate, $true)
            Write-Host 'G-buffer material alpha and slot 4 use backend-specific encodings and were checked against the fixture. Slot 3 RGB is compared as diffuse color.'
            for ($a = 0; $a -lt 9; ++$a) {
                if ($a -eq 4) { continue }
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
