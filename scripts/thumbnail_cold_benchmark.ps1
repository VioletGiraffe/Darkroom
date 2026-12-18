# Runs the release thumbnail benchmark with --cold on one folder of videos, or of images: the files are read from the disk.
# Needs an elevated prompt: purging the system's file cache is administrative.
# What it does and what to verify before trusting the numbers: docs/build.md, "Thumbnail benchmark".

[CmdletBinding(PositionalBinding = $false)]
param(
	# The videos or images, not its subfolders
	[Parameter(Mandatory)]
	[Alias('VideosFolder')]
	[string]$Folder,

	# Receives summary.txt, results.csv and stderr.txt; best on another drive than the files
	[Parameter(Mandatory)]
	[string]$OutFolder,

	# Read before each purge to evict the drive's own cache: at least 150 MiB, on the files' drive, and none of them
	[Parameter(Mandatory)]
	[string]$EvictFile,

	# Image thumbnails: --images, without the video options
	[switch]$Images,

	# Videos only: comma-separated, of qt, libav, libav-hw, libav-mixed and system
	[string]$Methods = 'libav,libav-hw',

	# Passed on to the benchmark, e.g. --qt-software, --positions first, --passes 1, --threads 6, or more image folders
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
if (-not (Test-Path $Folder -PathType Container)) { Fail "$Folder is not a folder." }

New-Item -ItemType Directory -Force -Path $OutFolder | Out-Null
# Qt's bundled FFmpeg writes its own messages to stderr; the benchmark's error, if it fails, is the file's last lines
$stderrPath = Join-Path $OutFolder 'stderr.txt'
$modeArguments = @(if ($Images) { '--images' } else { '--methods', $Methods, '--timeout', '20' })
& $benchmark $Folder --out $OutFolder @modeArguments --cold --evict $EvictFile @BenchmarkArguments 2> $stderrPath
$exitCode = $LASTEXITCODE
if ($exitCode -ne 0) { Get-Content $stderrPath -Tail 20 | ForEach-Object { [Console]::Error.WriteLine($_) } }
exit $exitCode
