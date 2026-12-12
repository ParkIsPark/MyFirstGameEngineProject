[CmdletBinding()]
param([ValidateSet(-1,0,1)][int]$Thread=-1, [string[]]$Device=@(), [switch]$RecordVulkanReferences)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
Set-Location -LiteralPath $root
. (Join-Path $PSScriptRoot 'RHIVulkanReference.ps1')
$evidence='.superpowers/sdd/2026-12-08-engine-refactor-batch17-vulkan-v5/editor-comparison'
New-Item -ItemType Directory -Force -Path $evidence | Out-Null
$oldLayer=$env:VK_LAYER_PATH; $oldAddLayer=$env:VK_ADD_LAYER_PATH
Add-Type -TypeDefinition @'
using System;
using System.IO;
public static class EditorImageComparison {
    public static bool Compare(string reference,string candidate,string rectFile,int region,bool corrupt) {
        byte[] a=File.ReadAllBytes(reference),b=File.ReadAllBytes(candidate);
        string[] parts=File.ReadAllText(rectFile).Split((char[])null,StringSplitOptions.RemoveEmptyEntries);
        if(parts.Length!=6) throw new InvalidDataException("invalid viewport metadata");
        int W=int.Parse(parts[0]),H=int.Parse(parts[1]),x=int.Parse(parts[2]),y=int.Parse(parts[3]),w=int.Parse(parts[4]),h=int.Parse(parts[5]);
        if(W<=0 || H<=0 || x<0 || y<0 || w<=0 || h<=0 || x+w>W || y+h>H || a.Length!=W*H*4 || b.Length!=a.Length) throw new InvalidDataException("image or rectangle size mismatch");
        if(corrupt) {
            int changed=0, required=(int)Math.Ceiling((region==0 ? w*h : W*H-w*h)*.001)+1;
            for(int j=1;j<H-1 && changed<required;++j) for(int i=1;i<W-1 && changed<required;++i) {
                bool inside=i>=x && i<x+w && j>=y && j<y+h;
                if((region==0) != inside) continue;
                int o=(j*W+i)*4; bool flat=true;
                for(int dy=-1;dy<=1;++dy) for(int dx=-1;dx<=1;++dx) for(int c=0;c<3;++c)
                    if(Math.Abs(a[o+c]-a[((j+dy)*W+i+dx)*4+c])>2) flat=false;
                if(flat) { b[o]=(byte)(a[o]<128 ? 255 : 0); ++changed; }
            }
            if(changed!=required) throw new InvalidDataException("negative control lacks interior pixels");
        }
        long[] sums=new long[3]; long over=0, count=0;
        for(int j=0;j<H;++j) for(int i=0;i<W;++i) {
            bool inside=i>=x && i<x+w && j>=y && j<y+h;
            if((region==0) != inside) continue;
            int o=(j*W+i)*4; bool large=false; ++count;
            for(int c=0;c<3;++c) {int d=Math.Abs(a[o+c]-b[o+c]); sums[c]+=d; if(d>8)large=true;}
            if(large) ++over;
        }
        bool ok=(double)over/count<=.001;
        for(int c=0;c<3;++c) ok &= (double)sums[c]/count<=.05;
        Console.WriteLine("{0} {1}: mean-byte={2:F6},{3:F6},{4:F6} over8={5:F6}% ({6}/{7}) {8}",candidate,region==0 ? "viewport":"UI",(double)sums[0]/count,(double)sums[1]/count,(double)sums[2]/count,100.0*over/count,over,count,ok ? "PASS":"FAIL");
        return ok;
    }
}
'@
function Capture([string]$backend,[int]$thread,[string]$device,[string]$destination,[bool]$checkGrid=$false) {
    New-Item -ItemType Directory -Force -Path $destination | Out-Null
    Remove-Item -LiteralPath (Join-Path $destination 'editor.png') -ErrorAction SilentlyContinue
    $args=@("--rhi=$backend",'--editor-compare',"--thread=$thread","--output-dir=$destination","--capture=$destination/editor.png")
    if($device) { $args += "--device=$device" }
    if($checkGrid) { $args += '--grid-occlusion' }
    $log=Join-Path $destination 'capture.log'; $old=$ErrorActionPreference; $ErrorActionPreference='Continue'
    try { & .\bin\Test.exe @args *> $log; $code=$LASTEXITCODE } finally { $ErrorActionPreference=$old }
    $text=Get-Content -LiteralPath $log -Raw
    if($code -ne 0 -or $text -match '\[Screenshot\] failed:') { throw "editor capture failed: $log" }
    if($text -match '(?m)^SKIP:') { Write-Host ($text | Select-String 'SKIP:').Line; return $false }
    if($text -notmatch '\[Editor comparison\] PASS validation=0') { throw "editor capture did not pass: $log" }
    if($backend -eq 'vulkan' -and $text -notmatch 'validation layer enabled') { throw "Vulkan validation unavailable: $log" }
    if($checkGrid) {
        foreach($shading in @('phong','flat')) {
            $check = $text | Select-String "(?m)^\[Editor grid\] grid-$shading PASS [^\r\n]*"
            if(!$check) { throw "editor grid occlusion check missing: $log" }
            Write-Host "$backend $device t$thread $($check.Matches.Value)"
        }
    }
    return $true
}
try {
    $env:VK_ADD_LAYER_PATH=(Resolve-Path 'Tools/VulkanLayers32/bin').Path; $env:VK_LAYER_PATH=$env:VK_ADD_LAYER_PATH
    $threads=if($Thread -eq -1){@(0,1)}else{@($Thread)}; $devices=if($Device.Count){$Device}else{@('NVIDIA','AMD')}
    $layerChecked=$false; $negativeChecked=$false; $failures=@()
    foreach($thread in $threads) {
        $checkGrid=$thread -eq $threads[0]
        $reference=Join-Path $evidence "gl-t$thread"; if(!(Capture 'gl' $thread '' $reference $checkGrid)){throw 'GL editor capture skipped'}
        foreach($device in $devices) {
            $candidate=Join-Path $evidence "vk-$device-t$thread"; if(!(Capture 'vulkan' $thread $device $candidate $checkGrid)){continue}
            if(!$layerChecked) {
                $empty=Join-Path $evidence 'empty-layer'; New-Item -ItemType Directory -Force $empty | Out-Null
                $saved=$env:VK_LAYER_PATH; $savedAdd=$env:VK_ADD_LAYER_PATH; $rejected=$false
                try {
                    $env:VK_LAYER_PATH=(Resolve-Path $empty).Path; $env:VK_ADD_LAYER_PATH=$env:VK_LAYER_PATH
                    try {$null=Capture 'vulkan' $thread $device (Join-Path $evidence 'layer-negative')} catch {if($_.Exception.Message -notmatch '^Vulkan validation unavailable:'){throw}; $rejected=$true}
                } finally {$env:VK_LAYER_PATH=$saved; $env:VK_ADD_LAYER_PATH=$savedAdd}
                if(!$rejected){throw 'validation layer negative control did not fail'}; Write-Host 'validation layer negative control PASS'; $layerChecked=$true
            }
            $candidateImage=Join-Path $candidate 'editor.bin'
            $rect=Join-Path $candidate 'viewport.txt'
            $viewport=(Get-Content $rect -Raw).Trim()
            if((Get-Content (Join-Path $reference 'viewport.txt') -Raw).Trim() -ne $viewport){throw "editor viewport mismatch: $candidate"}
            # The UI layer still uses the same source draw data across RHIs.
            $glImage=Join-Path $reference 'editor.bin'
            if(![EditorImageComparison]::Compare($glImage,$candidateImage,$rect,1,$false)){$failures+="$candidate UI"}
            Write-Host 'Editor Phong viewport uses a Vulkan reference for normalized highlights. The UI remains a GL/Vulkan comparison.'
            $vkReference=Get-RHIVulkanReference 'editor' $candidate @('editor.bin','editor.png','viewport.txt') $RecordVulkanReferences
            if($RecordVulkanReferences){continue}
            if((Get-Content (Join-Path $vkReference 'viewport.txt') -Raw).Trim() -ne $viewport){throw "editor Vulkan reference viewport mismatch: $candidate"}
            $vkImage=Join-Path $vkReference 'editor.bin'
            if(![EditorImageComparison]::Compare($vkImage,$candidateImage,$rect,0,$false)){$failures+="$candidate viewport"}
            if(!$negativeChecked) {
                if([EditorImageComparison]::Compare($vkImage,$candidateImage,$rect,0,$true)){throw 'viewport negative control did not fail'}
                if([EditorImageComparison]::Compare($glImage,$candidateImage,$rect,1,$true)){throw 'UI negative control did not fail'}
                Write-Host 'viewport and UI interior negative controls PASS'; $negativeChecked=$true
            }
        }
    }
    if(!$layerChecked){Write-Host 'SKIP: all requested Vulkan devices unavailable'}
    if($failures.Count){throw "editor comparison failed: $($failures -join ', ')"}
} finally {$env:VK_LAYER_PATH=$oldLayer; $env:VK_ADD_LAYER_PATH=$oldAddLayer}
