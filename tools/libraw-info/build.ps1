# Builds libraw_info into bin\<configuration>. Exit codes as scripts\build.ps1's.
# build.bat starts this script, the execution policy being what it is.

[CmdletBinding(PositionalBinding = $false)]
param(
	[ValidateSet('release', 'debug')]
	[string]$Configuration = 'release'
)

. (Join-Path $PSScriptRoot '..\..\scripts\environment.ps1')

Install-VcpkgDependencies
Invoke-Qmake 'libraw-info.pro' $PSScriptRoot
Invoke-MSBuild 'tools\libraw-info\libraw_info.vcxproj' @('Build') $Configuration ''
exit 0
