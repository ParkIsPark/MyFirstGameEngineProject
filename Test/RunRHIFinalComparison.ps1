[CmdletBinding()]
param([string[]]$Scene = @(), [ValidateSet(-1,0,1)][int]$Thread = -1, [string[]]$Device = @(),
      [switch]$RecordVulkanReferences)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
. (Join-Path $PSScriptRoot 'RHIVulkanReference.ps1')
$oldLayer = $env:VK_LAYER_PATH
$oldAddLayer = $env:VK_ADD_LAYER_PATH
$evidence = '.superpowers/sdd/2026-12-07-engine-refactor-batch16-vulkan-v4/final-comparison'
New-Item -ItemType Directory -Path $evidence -Force | Out-Null
Add-Type -TypeDefinition @"
using System;
using System.IO;
public static class FinalComparison {
    const int Width=320, Height=240, Pixels=Width*Height;
    public static bool Compare(string reference, string candidate, bool corrupt, double meanLimit) {
        byte[] a=File.ReadAllBytes(reference), b=File.ReadAllBytes(candidate);
        if (a.Length != Pixels*4 || b.Length != a.Length) throw new InvalidDataException("final image dimensions mismatch");
        if (corrupt) {
            int changed=0;
            for (int y=1; y<Height-1 && changed<100; ++y) for (int x=1; x<Width-1 && changed<100; ++x) {
                int p=y*Width+x, o=p*4;
                bool interior=true;
                for (int dy=-1; dy<=1; ++dy) for (int dx=-1; dx<=1; ++dx) {
                    int n=((y+dy)*Width+x+dx)*4;
                    for(int c=0;c<3;++c) if(Math.Abs(a[o+c]-a[n+c])>2) interior=false;
                }
                if (!interior) continue;
                b[o]=(byte)(a[o]<128 ? 255 : 0); ++changed;
            }
            if (changed!=100) throw new InvalidDataException("negative control lacks interior pixels");
        }
        double[] sum=new double[3]; int over=0;
        for (int p=0;p<Pixels;++p) {
            bool large=false;
            for(int c=0;c<3;++c) { int d=Math.Abs(a[p*4+c]-b[p*4+c]); sum[c]+=d; if(d>8) large=true; }
            if(large) ++over;
        }
        bool ok=over<=Pixels*.001;
        foreach(double value in sum) ok &= value/Pixels<=meanLimit;
        Console.WriteLine("{0}: mean-byte={1:F6},{2:F6},{3:F6} limit={4:F2}/255 over8={5}/{6}: {7}",candidate,sum[0]/Pixels,sum[1]/Pixels,sum[2]/Pixels,meanLimit,over,Pixels,ok ? "PASS":"FAIL");
        return ok;
    }
}
"@
function Invoke-Capture([string]$backend,[string]$scene,[int]$thread,[string]$device,[string]$destination) {
    New-Item -ItemType Directory -Path $destination -Force | Out-Null
    $arguments=@("--rhi=$backend",'--rhi-final-compare',"--scene=$scene","--thread=$thread","--output-dir=$destination")
    if($device) { $arguments += "--device=$device" }
    $log=Join-Path $destination 'capture.log'
    $previous=$ErrorActionPreference; $ErrorActionPreference='Continue'
    try { & .\bin\Test.exe @arguments *> $log; $code=$LASTEXITCODE } finally { $ErrorActionPreference=$previous }
    $text=Get-Content -LiteralPath $log -Raw
    if($code -ne 0) { throw "capture failed: $log" }
    if($text -match '(?m)^SKIP:') { Write-Host ($text | Select-String 'SKIP:').Line; return $false }
    if($text -notmatch '\[RHI final comparison\] PASS') { throw "missing capture success: $log" }
    if($backend -eq 'vulkan' -and $text -notmatch 'validation layer enabled') { throw "Vulkan validation unavailable: $log" }
    if($backend -eq 'vulkan' -and $text -notmatch '\[RHI final comparison\] PASS validation=0(?:\s|$)') { throw "Vulkan validation messages: $log" }
    return $true
}
function Test-ValidationNegative([string]$device) {
    $empty=Join-Path $evidence 'empty-validation-layer-path'; New-Item -ItemType Directory -Force -Path $empty | Out-Null
    $prior=$env:VK_LAYER_PATH; $priorAdd=$env:VK_ADD_LAYER_PATH; $rejected=$false
    try {
        $env:VK_LAYER_PATH=(Resolve-Path $empty).Path; $env:VK_ADD_LAYER_PATH=$env:VK_LAYER_PATH
        try { $null=Invoke-Capture 'vulkan' '1' 0 $device (Join-Path $evidence 'validation-negative') }
        catch { if($_.Exception.Message -notmatch '^Vulkan validation unavailable:') { throw }; $rejected=$true }
    } finally { $env:VK_LAYER_PATH=$prior; $env:VK_ADD_LAYER_PATH=$priorAdd }
    if(!$rejected) { throw 'validation-layer negative control did not reject capture' }
    Write-Host 'validation-layer negative control PASS'
}
try {
    $env:VK_ADD_LAYER_PATH=(Resolve-Path -LiteralPath 'Tools/VulkanLayers32/bin').Path
    $env:VK_LAYER_PATH=$env:VK_ADD_LAYER_PATH
    $allScenes=@('1','2','3','4a','4at','4b','4bt','4c','5','5d','6','6b','7','7d','7b','8','depth')
    $scenes=if($Scene.Count) { $Scene } else { $allScenes }
    foreach($scene in $scenes) { if($scene -notin $allScenes) { throw "unknown scene: $scene" } }
    # These modes share their lighting formulas: diffuse-only, Flat/Gouraud
    # forward, no direct light, and depth. 5d isolates texture sampling with
    # AO and specular disabled. 4at/4bt cover ambient-only checker textures in
    # both forward modes. 7d retains HDR sky and diffuse across RHIs.
    $crossBackend=@('1','2','3','4a','4at','4b','4bt','5d','6b','7d','depth')
    $threads=if($Thread -eq -1) { @(0,1) } else { @($Thread) }
    $devices=if($Device.Count) { $Device } else { @('NVIDIA','AMD') }
    $negativeDone=$false; $validationDone=$false; $failures=@()
    foreach($thread in $threads) { foreach($scene in $scenes) {
        $glParity=$scene -in $crossBackend
        $meanLimit=if($glParity -and $scene -eq '7d') { 0.25 } else { 0.05 }
        if($glParity) {
            $reference=Join-Path $evidence "gl-s${scene}-t${thread}"
            if(!(Invoke-Capture 'gl' $scene $thread '' $reference)) { throw 'OpenGL capture skipped' }
        } else {
            $reason=if($scene -eq '5') {'normalized Phong highlights and textured ambient'} else {'normalized Phong highlights'}
            Write-Host "Scene $scene t$thread uses a Vulkan reference for $reason. GL uses legacy Phong."
        }
        foreach($device in $devices) {
            $candidate=Join-Path $evidence "vk-$device-s${scene}-t${thread}"
            if(!(Invoke-Capture 'vulkan' $scene $thread $device $candidate)) { continue }
            if(!$validationDone) { Test-ValidationNegative $device; $validationDone=$true }
            if(!$glParity) {
                $reference=Get-RHIVulkanReference 'final' $candidate @('final.bin','final.png') $RecordVulkanReferences
                if($RecordVulkanReferences) { continue }
            }
            if(![FinalComparison]::Compare((Join-Path $reference 'final.bin'),(Join-Path $candidate 'final.bin'),$false,$meanLimit)) { $failures += $candidate }
            if(!$negativeDone) {
                if([FinalComparison]::Compare((Join-Path $reference 'final.bin'),(Join-Path $candidate 'final.bin'),$true,0.25)) { throw 'interior negative control did not fail at the 0.25/255 limit' }
                Write-Host 'interior-pixel negative control PASS'; $negativeDone=$true
            }
        }
    } }
    # A finite point light outside every surface must match the same Vulkan
    # scene without a point light, byte for byte.
    foreach ($device in $devices) {
        $captureId = [Guid]::NewGuid().ToString('N')
        $without = Join-Path $evidence "vk-$device-radius-none-$captureId"
        $bounded = Join-Path $evidence "vk-$device-radius-bounded-$captureId"
        $haveWithout = Invoke-Capture 'vulkan' '6b' 0 $device $without
        $haveBounded = Invoke-Capture 'vulkan' 'radius' 0 $device $bounded
        if (!$haveWithout -or !$haveBounded -or
            !(Test-Path -LiteralPath (Join-Path $without 'final.bin') -PathType Leaf) -or
            !(Test-Path -LiteralPath (Join-Path $bounded 'final.bin') -PathType Leaf)) {
            throw "finite point radius capture missing: $device"
        }
        if ($haveWithout -and $haveBounded) {
            $a = [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $without 'final.bin')))
            $b = [Convert]::ToBase64String([IO.File]::ReadAllBytes((Join-Path $bounded 'final.bin')))
            if ($a -cne $b) { throw "finite point radius changes unlit Vulkan output: $device" }
            Write-Host "Vulkan finite point radius $device byte-identical to no light PASS"
        }
    }
    if(!$validationDone) { Write-Host 'SKIP: all requested Vulkan devices unavailable' }
    if($failures.Count) { throw "final comparison failed: $($failures -join ', ')" }
} finally { $env:VK_LAYER_PATH=$oldLayer; $env:VK_ADD_LAYER_PATH=$oldAddLayer }
