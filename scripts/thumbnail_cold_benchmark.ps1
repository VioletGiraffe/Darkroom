# Runs the release thumbnail benchmark with --cold on one folder of videos: the grabs read the files from the disk.
# Needs an elevated prompt: purging the system's file cache is administrative.
# What it does and what to verify before trusting the numbers: docs/build.md, "Thumbnail benchmark".

[CmdletBinding(PositionalBinding = $false)]
param(
	# The videos, not its subfolders
	[Parameter(Mandatory)]
	[string]$VideosFolder,

	# Receives summary.txt, results.csv and stderr.txt; best on another drive than the videos
	[Parameter(Mandatory)]
	[string]$OutFolder,

	# Comma-separated, of qt, libav, libav-hw and system
	[string]$Methods = 'qt,libav,libav-hw',

	# Passed on to the benchmark, e.g. --qt-software, --positions first or --passes 1
	[Parameter(ValueFromRemainingArguments)]
	[string[]]$BenchmarkArguments = @()
)

$ErrorActionPreference = 'Stop'

function Fail([string]$message)
{
	[Console]::Error.WriteLine($message)
	exit 2
}

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { Fail 'Run this from an elevated prompt.' }

. (Join-Path $PSScriptRoot 'qt-environment.ps1')

$benchmark = Join-Path $repositoryRoot 'bin\release\thumbnail_benchmark.exe'
if (-not (Test-Path $benchmark)) { Fail "$benchmark is not built: run_tests.ps1 -Configuration release -BuildOnly builds it." }
if (-not (Test-Path $VideosFolder -PathType Container)) { Fail "$VideosFolder is not a folder." }

New-Item -ItemType Directory -Force -Path $OutFolder | Out-Null
# Qt's bundled FFmpeg writes its own messages to stderr; the benchmark's error, if it fails, is the file's last lines
$stderrPath = Join-Path $OutFolder 'stderr.txt'
& $benchmark $VideosFolder --out $OutFolder --methods $Methods --timeout 20 --cold @BenchmarkArguments 2> $stderrPath
$exitCode = $LASTEXITCODE
if ($exitCode -ne 0) { Get-Content $stderrPath -Tail 20 | ForEach-Object { [Console]::Error.WriteLine($_) } }
exit $exitCode
