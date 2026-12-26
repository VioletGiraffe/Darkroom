# Runs the release media benchmark with --cold on one folder of videos, or of images: the files are read from the disk.
# Needs an elevated prompt: purging the system's file cache is administrative.
# What it does and what to verify before trusting the numbers: docs/build.md, "Media benchmark".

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

	# The files are on this VHDX's volume (cold_volume.ps1 -Setup): it is remounted in place of each purge of the whole file cache
	[string]$VhdxPath,

	# Image thumbnails: --images, without the video options
	[switch]$Images,

	# Videos only: comma-separated, of qt, libav, libav-hw, libav-staged and system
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

try { . (Join-Path $PSScriptRoot 'qt-environment.ps1') } catch { Fail $_.Exception.Message }

$benchmark = Join-Path $repositoryRoot 'bin\release\media_benchmark.exe'
if (-not (Test-Path $benchmark)) { Fail "$benchmark is not built: run_tests.ps1 -Configuration release -BuildOnly builds it." }

$remountArguments = @()
if ($VhdxPath)
{
	# The volume goes back at the folder's drive letter: the benchmark keeps the paths it probed
	# Not PowerShell's path resolution: it fails on a drive that is not mounted yet
	$driveLetter = [IO.Path]::Combine($PWD.ProviderPath, $Folder).Substring(0, 1)
	$shell = (Get-Process -Id $PID).Path
	$volumeArguments = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $PSScriptRoot 'cold_volume.ps1'), '-Remount', '-VhdxPath', $VhdxPath,
		'-DriveLetter', $driveLetter)
	& $shell @volumeArguments
	if ($LASTEXITCODE -ne 0) { Fail "Mounting $VhdxPath at ${driveLetter}:, the folder's drive, failed" }
	# One --remount per argument: Windows PowerShell mangles the embedded quotes a single command line would need
	$remountArguments = @(@($shell) + $volumeArguments | ForEach-Object { "--remount=$_" })
}
if (-not (Test-Path $Folder -PathType Container)) { Fail "$Folder is not a folder." }

New-Item -ItemType Directory -Force -Path $OutFolder | Out-Null
# Qt's bundled FFmpeg writes its own messages to stderr; the benchmark's error, if it fails, is the file's last lines
$stderrPath = Join-Path $OutFolder 'stderr.txt'
$modeArguments = @(if ($Images) { '--images' } else { '--methods', $Methods, '--timeout', '20' })
& $benchmark $Folder --out $OutFolder @modeArguments --cold --evict $EvictFile @remountArguments @BenchmarkArguments 2> $stderrPath
$exitCode = $LASTEXITCODE
if ($exitCode -ne 0) { Get-Content $stderrPath -Tail 20 | ForEach-Object { [Console]::Error.WriteLine($_) } }
exit $exitCode
