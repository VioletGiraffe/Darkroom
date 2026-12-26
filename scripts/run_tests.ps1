# Builds Tests.pro and runs DarkroomTests. Exit code: 1 on a build or test failure, 2 when the environment is incomplete
# (see environment.ps1).
# Windows PowerShell 5.1 is enough; run_tests.bat starts this script, the execution policy being what it is.

# No positional binding: every parameter is named, so that a Catch2 spec cannot bind to one by position
[CmdletBinding(PositionalBinding = $false)]
param(
	[ValidateSet('release', 'debug')]
	[string]$Configuration = 'release',

	# -BuildOnly builds without running; -NoBuild runs what is already built
	[switch]$BuildOnly,
	[switch]$NoBuild,

	# Overrides the toolset qmake writes into the projects; not older than the vcpkg triplet's (vcpkg-triplets/)
	[string]$PlatformToolset,

	# qmake CONFIG names for this build: -QmakeConfig prefer_nvidia_gpu (see docs/build.md)
	[string[]]$QmakeConfig,

	# Arguments for DarkroomTests, e.g. a Catch2 test spec
	[Parameter(ValueFromRemainingArguments)]
	[string[]]$TestArguments
)

try { . (Join-Path $PSScriptRoot 'environment.ps1') } catch { [Console]::Error.WriteLine($_.Exception.Message); exit 2 }

if (-not $NoBuild)
{
	Install-VcpkgDependencies
	# run_tests.bat passes "a,b" as one string
	Invoke-Qmake 'Tests.pro' -arguments @(foreach ($names in $QmakeConfig) { $names -split ',' | Where-Object { $_ } | ForEach-Object { "CONFIG+=$_" } })
	# The media benchmark is only built: so that it keeps compiling
	Invoke-MSBuild 'Tests.sln' @('DarkroomTests', 'media_benchmark') $Configuration $PlatformToolset
}
if ($BuildOnly) { exit 0 }

$executable = Join-Path $repositoryRoot "bin\$Configuration\DarkroomTests.exe"
if (-not (Test-Path $executable))
{
	Write-Host 'DarkroomTests: not built'
	exit 1
}

# --warn NoTests: a filter that matches nothing exits 0 otherwise, so a broken one would pass silently
& $executable @TestArguments --warn NoTests
if ($LASTEXITCODE -ne 0) { exit 1 }
exit 0
