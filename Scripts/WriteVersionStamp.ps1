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

# An absolute path: [IO.File] below resolves a relative one against the process's directory, which
# need not be PowerShell's current location.
$ProjectRoot = (Resolve-Path -LiteralPath $ProjectRoot).ProviderPath
$stamp = Join-Path $ProjectRoot "Intermediate\RammpUIVersion.txt"

# The same command, checks and fallback as GitDescribe in RammpUI.Build.cs, read as UTF-8 as it
# reads it, so both write the same value: one line, without a quote or backslash (it goes into a C++
# string), else "unknown".
$utf8 = New-Object System.Text.UTF8Encoding $false
$version = "unknown"
$consoleEncoding = $null
try {
    $consoleEncoding = [Console]::OutputEncoding
    [Console]::OutputEncoding = $utf8
} catch {
    # No console to set: git's output is read in the default encoding.
}
try {
    $out = @(& git -C $ProjectRoot describe --tags --always --long 2>$null)
    if ($LASTEXITCODE -eq 0 -and $out.Count -eq 1) {
        $v = "$($out[0])".Trim()
        if ($v -and $v.IndexOfAny([char[]]'"\') -lt 0) { $version = $v }
    }
} catch {
    # No git on the PATH: the build says "unknown" too.
} finally {
    if ($consoleEncoding) { try { [Console]::OutputEncoding = $consoleEncoding } catch { } }
}

$old = $null
# [IO.File] and [IO.Directory] take the path literally (Test-Path would read [ ] in it as wildcards).
if ([IO.File]::Exists($stamp)) { $old = [IO.File]::ReadAllText($stamp, $utf8).Trim() }

if ($old -cne $version) {  # case-sensitive: a tag renamed only in case is a new version
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($stamp))
    [IO.File]::WriteAllText($stamp, $version, $utf8)
    if ($old) { Write-Host "Version $version (was $old): RammpUI rebuilds with it." }
    else { Write-Host "Version $version recorded in $stamp." }
} else {
    Write-Host "Version $version (unchanged)."
}
