<#
.SYNOPSIS
    Records the repository's version for RammpUI.Build.cs, so a new tag rebuilds with it.

.DESCRIPTION
    RammpUI.Build.cs bakes `git describe --tags --always --long` into the build (Settings > About
    shows it). UnrealBuildTool only reruns those rules when a file they list changes. A commit,
    checkout or fetch moves one of the files under .git it lists; a tag made here (`git tag`) only
    adds a file of its own, so a build right after tagging would keep the old version.

    This writes the current `git describe` to Intermediate\RammpUIVersion.txt, which
    RammpUI.Build.cs also lists, but only when it differs from what the file holds: a new version
    reruns the rules and rebuilds the module with it, and an unchanged one rebuilds nothing.
    The packaging scripts (BuildWindowsX86_64.ps1, BuildLinuxArm64.ps1) run it before UAT. Run it
    by hand before building from an IDE after tagging.

.PARAMETER ProjectRoot
    The repository root (default: this script's parent folder's parent).

.EXAMPLE
    .\Scripts\WriteVersionStamp.ps1
#>
[CmdletBinding()]
param(
    [string]$ProjectRoot = (Split-Path -Parent (Split-Path -Parent $PSCommandPath))
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$stamp = Join-Path $ProjectRoot "Intermediate\RammpUIVersion.txt"

# The same command and fallback as RammpUI.Build.cs.
$version = "unknown"
try {
    $out = & git -C $ProjectRoot describe --tags --always --long 2>$null
    if ($LASTEXITCODE -eq 0 -and $out) { $version = "$out".Trim() }
} catch {
    # No git on the PATH: the build says "unknown" too.
}

$old = $null
if (Test-Path $stamp) { $old = (Get-Content -Raw $stamp).Trim() }

if ($old -cne $version) {  # case-sensitive: a tag renamed only in case is a new version
    New-Item -ItemType Directory -Force (Split-Path -Parent $stamp) | Out-Null
    Set-Content -Path $stamp -Value $version -NoNewline -Encoding ascii
    if ($old) { Write-Host "Version $version (was $old): RammpUI rebuilds with it." }
    else { Write-Host "Version $version recorded in $stamp." }
} else {
    Write-Host "Version $version (unchanged)."
}
