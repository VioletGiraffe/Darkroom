# Dot-sourced by build.ps1 and run_tests.ps1. Puts the Qt kit (qt-environment.ps1) and the MSVC environment
# (msvc-environment.ps1) in place and sets:
#   $repositoryRoot - the Darkroom checkout
#   $qmake          - the kit's qmake.exe
#   $vcpkg          - vcpkg.exe
# Throws when the environment is incomplete: `exit` in a dot-sourced script ends only that script, not its caller.
#
# vcpkg comes from VCPKG_ROOT, else from PATH.
# MSBuild and qmake need the MSVC environment: qmake probes cl for the compiler version and writes the matching toolset
# into the projects it generates.

. (Join-Path $PSScriptRoot 'qt-environment.ps1')

$qmake = Join-Path $env:QT_ROOT_DIR 'bin\qmake.exe'
if (-not (Test-Path $qmake)) { throw "No qmake.exe under `"$env:QT_ROOT_DIR\bin`"." }

# Before the MSVC environment, which can set VCPKG_ROOT to Visual Studio's own vcpkg
$vcpkg = if ($env:VCPKG_ROOT) { Join-Path $env:VCPKG_ROOT 'vcpkg.exe' } else { (Get-Command vcpkg -ErrorAction SilentlyContinue).Source }
if (-not $vcpkg -or -not (Test-Path $vcpkg)) { throw 'vcpkg was not found: set VCPKG_ROOT to its directory or put it on PATH.' }

. (Join-Path $PSScriptRoot 'msvc-environment.ps1')

# Installs vcpkg.json's dependencies for the triplet vcpkg.pri links against. Exits with code 1 when the install fails.
function Install-VcpkgDependencies
{
	& $vcpkg install --triplet x64-windows-static-md "--x-manifest-root=$repositoryRoot"
	if ($LASTEXITCODE -ne 0) { exit 1 }
}

# Runs qmake on a project in directory, by default the repository root, with qmake's extra arguments (CONFIG+=name).
# Exits with code 1 when qmake fails.
function Invoke-Qmake([string]$project, [string]$directory = $repositoryRoot, [string[]]$arguments = @())
{
	# A kept .qmake.stash pins the toolchain probed when it was written, so every run probes the current one instead.
	# One is written per subproject build directory, and qmake also searches upward, so the sweep covers the repository.
	Get-ChildItem $repositoryRoot -Recurse -Force -Filter '.qmake.stash' -ErrorAction SilentlyContinue | Remove-Item -Force

	Push-Location $directory
	try
	{
		& $qmake -v
		& $qmake -tp vc -r $project @arguments
		if ($LASTEXITCODE -ne 0) { exit 1 }
	}
	finally { Pop-Location }
}

# Builds the given targets of a solution or project file, by path relative to the repository root.
# Targets are project names, or a target such as Build or Rebuild.
# Exits with code 1 on a build failure.
# platformToolset overrides the toolset qmake wrote into the projects; empty keeps it.
function Invoke-MSBuild([string]$solution, [string[]]$targets, [string]$configuration, [string]$platformToolset)
{
	$properties = "/p:Configuration=$configuration"
	if ($platformToolset) { $properties += ";PlatformToolset=$platformToolset" }
	# msbuild, not nmake: it also rebuilds what the compiler command line changed for, such as the Qt include paths
	msbuild (Join-Path $repositoryRoot $solution) "/t:$($targets -join ';')" /nologo /m /v:minimal /clp:Summary $properties
	if ($LASTEXITCODE -ne 0) { exit 1 }
}
