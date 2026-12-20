<#
.SYNOPSIS
  Configure and build CapkfaPlus (no vcpkg).
.DESCRIPTION
  Loads the Visual Studio x64 developer environment, then runs the CMake preset.
  The first run also builds the third-party dependencies once into
  third_party\install (set $env:CAPKFA_DEPS_DIR to share them between clones).
.EXAMPLE
  .\build.ps1                    # release preset, all targets
  .\build.ps1 debug
  .\build.ps1 release CapkfaPlus # single target
#>
param(
    [ValidateSet('release', 'debug', 'relwithdebinfo')]
    [string]$Preset = 'release',
    [string[]]$Target
)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot

# Visual Studio x64 developer environment (skipped when cl.exe is already on PATH).
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (-not (Test-Path -LiteralPath $vswhere)) { throw 'vswhere.exe not found: install Visual Studio 2022 with the C++ workload.' }
    $vsPath = & $vswhere -version '[17.0,18.0)' -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) { $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
    if (-not $vsPath) { throw 'No Visual Studio installation with the x64 C++ toolset was found.' }
    $vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvars64.bat'
    $envDump = & cmd.exe /d /s /c "`"$vcvars`" >nul 2>&1 && set"
    if ($LASTEXITCODE -ne 0) { throw "vcvars64.bat failed ($LASTEXITCODE)" }
    foreach ($line in $envDump) {
        $i = $line.IndexOf('=')
        if ($i -gt 0) { Set-Item -Path "Env:$($line.Substring(0, $i))" -Value $line.Substring($i + 1) }
    }

    # VS 2022 BuildTools ships CMake 3.31 whose cmake_host_system_information
    # misreports OS_PLATFORM as "x86" on x64 hosts.  If a newer VS (e.g. 18)
    # has a working CMake, prepend it so we get the correct arch detection
    # while keeping VS 2022's compiler and CUDA toolkit.
    $latestVs = & $vswhere -latest -products * -property installationPath
    if ($latestVs -and $latestVs -ne $vsPath) {
        $newerCmake = Join-Path $latestVs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
        if (Test-Path -LiteralPath (Join-Path $newerCmake 'cmake.exe')) {
            $env:PATH = "$newerCmake;$env:PATH"
        }
    }
}

# Native tools write warnings to stderr; judge them by exit code only.
$ErrorActionPreference = 'Continue'

if (-not (Test-Path -LiteralPath "cmake-build-$Preset\build.ninja")) {
    cmake --preset $Preset
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
$buildArgs = @('--build', '--preset', $Preset)
if ($Target) { $buildArgs += @('--target') + $Target }
cmake @buildArgs
exit $LASTEXITCODE
