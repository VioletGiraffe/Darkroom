# Dot-sourced by environment.ps1, and by scripts that only run what is built. Puts the Qt kit's bin on PATH and sets:
#   $repositoryRoot - the Darkroom checkout
# Exits with code 2 when the kit is not found.
#
# The Qt kit comes from QT_ROOT_DIR, or from a git-ignored local-env.ps1 beside this script that sets it.

function Fail-Environment([string]$message)
{
	[Console]::Error.WriteLine($message)
	exit 2
}

$repositoryRoot = Split-Path $PSScriptRoot -Parent

if (-not $env:QT_ROOT_DIR)
{
	$localEnvironment = Join-Path $PSScriptRoot 'local-env.ps1'
	if (Test-Path $localEnvironment) { . $localEnvironment }
}
if (-not $env:QT_ROOT_DIR)
{
	Fail-Environment "QT_ROOT_DIR is not set: set it to the Qt kit directory, the one holding bin\qmake.exe, or set it in a git-ignored local-env.ps1 beside this script."
}
# Executables built here need the Qt DLLs
$env:PATH = (Join-Path $env:QT_ROOT_DIR 'bin') + ';' + $env:PATH
