# Builds jpeg_transcode into bin\<configuration>. Exit codes as scripts\build.ps1's.
# build.bat starts this script, the execution policy being what it is.

[CmdletBinding(PositionalBinding = $false)]
param(
	[ValidateSet('release', 'debug')]
	[string]$Configuration = 'release'
)

try { . (Join-Path $PSScriptRoot '..\..\scripts\environment.ps1') } catch { [Console]::Error.WriteLine($_.Exception.Message); exit 2 }

Install-VcpkgDependencies
Invoke-Qmake 'jpeg-transcode.pro' $PSScriptRoot
Invoke-MSBuild 'tools\jpeg-transcode\jpeg_transcode.vcxproj' @('Build') $Configuration ''
exit 0
