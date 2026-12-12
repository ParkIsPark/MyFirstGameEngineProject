# Baselines live outside git. Recording is an explicit operation on a reviewed build.
function Get-RHIVulkanReference([string]$suite, [string]$candidate, [string[]]$files, [bool]$record) {
    $name = Split-Path -Leaf $candidate
    $reference = Join-Path $root ".superpowers/baseline-p0b/$suite/$name"
    if ($record) {
        New-Item -ItemType Directory -Force -Path $reference | Out-Null
        foreach ($file in $files) { Copy-Item -LiteralPath (Join-Path $candidate $file) -Destination $reference -Force }
        Write-Host "Recorded Vulkan reference $reference"
    } else {
        foreach ($file in $files) {
            if (!(Test-Path -LiteralPath (Join-Path $reference $file) -PathType Leaf)) {
                throw "Missing Vulkan reference $reference/$file. Restore the P0b capture or use -RecordVulkanReferences on a reviewed build."
            }
        }
        Write-Host "Comparing against Vulkan reference $reference"
    }
    return $reference
}
