# A fixed-size VHDX volume for cold benchmark runs: remounting it discards that volume's cache alone. Dot-sourced by
# cold_volume.ps1 and image_read_benchmark.ps1.
# Creating, mounting and dismounting a virtual disk needs an elevated prompt.

function Fail([string]$message)
{
	[Console]::Error.WriteLine($message)
	exit 2
}

function Assert-Elevated
{
	$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
	if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { Fail 'Run this from an elevated prompt.' }
}

# Requires an absolute path, as diskpart and the Storage cmdlets do.
# Leaves the VHDX attached read-write; without a drive letter, Windows assigns one.
function New-FixedVhdx([string]$vhdx, [int]$sizeMB, [string]$label, [string]$driveLetter = '')
{
	New-Item -ItemType Directory -Force -Path (Split-Path $vhdx -Parent) | Out-Null
	$diskpartScript = [IO.Path]::GetTempFileName()
	try
	{
		# Fixed size: an expanding file grows wherever the host has room, and seeks within it would be measured too
		Set-Content -Path $diskpartScript -Encoding Ascii -Value @(
			"create vdisk file=`"$vhdx`" maximum=$sizeMB type=fixed"
			"select vdisk file=`"$vhdx`""
			'attach vdisk'
			'create partition primary'
			"format fs=ntfs quick label=$label"
			$(if ($driveLetter) { "assign letter=$driveLetter" } else { 'assign' })
		)
		$output = diskpart /s $diskpartScript
		if ($LASTEXITCODE -ne 0) { Fail "diskpart failed to create $vhdx`n$($output -join "`n")" }
	}
	finally { Remove-Item $diskpartScript }
}

# Windows Search reading the files after a mount would warm the cache before the measured reads
function Disable-VolumeIndexing([string]$root)
{
	$volume = Get-CimInstance Win32_Volume -Filter "DriveLetter='$($root.Substring(0, 2))'"
	Set-CimInstance -InputObject $volume -Property @{ IndexingEnabled = $false }
}

function Dismount-Vhdx([string]$vhdx)
{
	if ((Get-DiskImage -ImagePath $vhdx).Attached) { Dismount-DiskImage -ImagePath $vhdx | Out-Null }
}

# Returns the volume's root, as X:\. An attached VHDX keeps its access mode.
# The letter appears shortly after the mount returns, and Windows may give the volume another one: with $driveLetter, it is moved there.
function Mount-Vhdx([string]$vhdx, [string]$access, [string]$driveLetter = '')
{
	if (-not (Get-DiskImage -ImagePath $vhdx).Attached) { Mount-DiskImage -ImagePath $vhdx -Access $access | Out-Null }
	for ($attempt = 0; $attempt -lt 50; ++$attempt)
	{
		$partition = Get-DiskImage -ImagePath $vhdx | Get-Disk | Get-Partition | Where-Object { [int][char]$_.DriveLetter -ne 0 } | Select-Object -First 1
		if ($partition) { break }
		Start-Sleep -Milliseconds 100
	}
	if (-not $partition) { Fail "$vhdx has no volume with a drive letter" }
	if (-not $driveLetter) { return "$($partition.DriveLetter):\" }
	if ($partition.DriveLetter -ne $driveLetter) { $partition | Set-Partition -NewDriveLetter $driveLetter }
	return "${driveLetter}:\"
}

# Returns the volume's root. Dismounting discards everything cached for the volume; read-only, so that reading writes nothing back.
function Remount-VhdxReadOnly([string]$vhdx, [string]$driveLetter = '')
{
	Dismount-Vhdx $vhdx
	return Mount-Vhdx $vhdx 'ReadOnly' $driveLetter
}
