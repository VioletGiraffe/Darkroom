# Runs image_read_benchmark.py on a dedicated VHDX volume, remounting it before every sample to discard its cache.
# Needs an elevated prompt: creating, mounting and dismounting a virtual disk is administrative.
# What to verify before trusting the numbers: docs/build.md, "Image read benchmark".

[CmdletBinding(PositionalBinding = $false)]
param(
	# The VHDX file, placed on the disk to measure
	[Parameter(Mandatory)]
	[string]$VhdxPath,

	# Creates the VHDX if missing and generates the benchmark files on it
	[switch]$Setup,

	# Rounds: every round times each variant on each layout once
	[int]$Samples = 0,

	# Per-sample CSV, appended to
	[string]$Out,

	# Remounts the VHDX read-only and prints its root: the benchmark runs this before every sample
	[switch]$Remount,

	# Passed on to the benchmark, e.g. --variants buffered,overlapped-q8 or --batch 60
	[Parameter(ValueFromRemainingArguments)]
	[string[]]$BenchmarkArguments = @()
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'vhdx_volume.ps1')
Assert-Elevated
if (-not $Remount -and -not $Setup -and $Samples -le 0) { Fail 'Nothing to do: pass -Setup, -Samples N, or both.' }
if ($Samples -gt 0 -and -not $Out) { Fail '-Samples needs -Out.' }

# diskpart and the Storage cmdlets both need absolute paths
$VhdxPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($VhdxPath)

if ($Remount)
{
	# The benchmark reads the root this prints: the letter can change from one mount to the next
	Remount-VhdxReadOnly $VhdxPath
	exit 0
}

$benchmark = Join-Path $PSScriptRoot 'image_read_benchmark.py'

if ($Setup)
{
	# Room for the default generation: two layouts of 2400 files and the filler, about 2.3 GiB
	if (-not (Test-Path $VhdxPath)) { New-FixedVhdx $VhdxPath 3072 'ImageReadBench' }

	$root = Mount-Vhdx $VhdxPath 'ReadWrite'
	Disable-VolumeIndexing $root

	# Layouts that already exist are kept, so an interrupted setup can simply be rerun
	& python $benchmark generate $root
	if ($LASTEXITCODE -ne 0) { Fail "Generating the benchmark files on $VhdxPath failed" }

	Dismount-Vhdx $VhdxPath
}

if ($Samples -gt 0)
{
	if (-not (Test-Path $VhdxPath)) { Fail "$VhdxPath does not exist: -Setup creates it." }

	# The same PowerShell runs the remounts
	$shell = (Get-Process -Id $PID).Path
	$remountCommand = @($shell, '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', $PSCommandPath, '-Remount', '-VhdxPath', $VhdxPath)

	# One --remount per argument: Windows PowerShell mangles the embedded quotes a single command line would need
	$remountArguments = @($remountCommand | ForEach-Object { "--remount=$_" })
	$root = Mount-Vhdx $VhdxPath 'ReadOnly'
	& python $benchmark run $root --samples $Samples --out $Out @remountArguments @BenchmarkArguments
	if ($LASTEXITCODE -ne 0) { Fail "The benchmark failed on $VhdxPath" }

	Dismount-Vhdx $VhdxPath
}
