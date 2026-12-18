# A fixed-size VHDX volume for cold benchmark runs: remounting it discards that volume's cache alone, and the system's own files stay cached.
# Needs an elevated prompt: creating, mounting and dismounting a virtual disk is administrative.
# How the thumbnail benchmark uses it, and why: docs/build.md, "Thumbnail benchmark".

[CmdletBinding(PositionalBinding = $false)]
param(
	[Parameter(Mandatory)]
	[string]$VhdxPath,

	# Creates the VHDX at -DriveLetter, copies these folders into its root, each with its subfolders, and leaves it mounted read-only
	[string[]]$Setup = @(),

	# With -Setup: the VHDX's size; by default the folders' size plus 10% and 1 GB
	[int]$SizeGB = 0,

	# The benchmark keeps the paths it probed: every mount must put the volume back at this letter
	[ValidatePattern('^[D-Z]$')]
	[string]$DriveLetter = 'V',

	# Detaches the VHDX and attaches it again read-only: thumbnail_benchmark --remount runs this in place of each purge of the file cache
	[switch]$Remount,

	# Detaches the VHDX
	[switch]$Dismount
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'vhdx_volume.ps1')
Assert-Elevated

# diskpart and the Storage cmdlets both need absolute paths
$VhdxPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($VhdxPath)
# powershell -File passes "a,b" as one string, not as an array
$Setup = @($Setup -split ',' | ForEach-Object Trim | Where-Object { $_ })
if ($Setup.Count + [int]$Remount.IsPresent + [int]$Dismount.IsPresent -eq 0) { Fail 'Nothing to do: pass -Setup <folders>, -Remount or -Dismount.' }

function New-ColdVolume
{
	if (Test-Path $VhdxPath) { Fail "$VhdxPath exists: delete it first, or -Remount it." }
	if (Test-Path "${DriveLetter}:\") { Fail "${DriveLetter}: is taken: pass another -DriveLetter." }
	foreach ($folder in $Setup) { if (-not (Test-Path $folder -PathType Container)) { Fail "$folder is not a folder." } }

	$bytes = ($Setup | ForEach-Object { Get-ChildItem -Path $_ -Recurse -File } | Measure-Object -Property Length -Sum).Sum
	$sizeMB = if ($SizeGB -gt 0) { $SizeGB * 1024 } else { [int][Math]::Ceiling($bytes * 1.1 / 1MB) + 1024 }
	New-FixedVhdx $VhdxPath $sizeMB 'ColdBench' $DriveLetter
	Disable-VolumeIndexing "${DriveLetter}:\"
	foreach ($folder in $Setup) { Copy-Item -Path $folder -Destination "${DriveLetter}:\" -Recurse }
}

if ($Setup.Count -gt 0) { New-ColdVolume }
if ($Dismount) { Dismount-Vhdx $VhdxPath }
else { Remount-VhdxReadOnly $VhdxPath $DriveLetter | Out-Null }
exit 0
