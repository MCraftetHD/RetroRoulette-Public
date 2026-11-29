<#
.SYNOPSIS
    Unattended first-time Windows setup and build script for Retro Roulette.
.DESCRIPTION
    Installs all tools required to build and run Retro Roulette (and native NES/SNES
    game runners) on Windows 10/11 x64 without manual prompts:
      - Git for Windows (Git + Git Bash)
      - CMake 3.21+
      - Python 3.11+
      - Visual Studio 2022 Build Tools (Desktop development with C++ + Windows SDK)
      - Rustup + stable Rust toolchain (for SNES native builds)
      - Qt 6 MSVC 2022 64-bit via aqtinstall (Core, Gui, Widgets, Network, Multimedia, WebSockets)

    Can be run directly from a cloned repository or piped from PowerShell:
      irm https://raw.githubusercontent.com/MCraftetHD/retro-roulette/main/scripts/windows-setup.ps1 | iex
#>
[CmdletBinding()]
param(
    [string]$InstallDir = '',
    [string]$RepoUrl = 'https://github.com/MCraftetHD/retro-roulette.git',
    [string]$QtVersion = '6.8.3',
    [string]$QtInstallDir = '',
    [switch]$ToolsOnly,
    [switch]$RuntimeOnly,
    [switch]$SkipQt,
    [switch]$SkipSnesTools,
    [switch]$SkipBuild,
    [switch]$Launch,
    [switch]$PauseOnError
)

$ErrorActionPreference = 'Stop'
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
} catch {}
$script:ScriptFilePath = $PSCommandPath
$script:Winget = $null
$script:PythonExecutable = $null
$script:CMakeExecutable = $null
$script:QtKitPath = $null

function Write-Step([string]$Message) {
    Write-Host "`n==> $Message" -ForegroundColor Cyan
}

function Get-PythonCandidateDirs {
    $dirs = @()
    $bases = @()
    if ($env:LOCALAPPDATA) {
        $bases += (Join-Path $env:LOCALAPPDATA 'Programs\Python')
        $bases += (Join-Path $env:LOCALAPPDATA 'Python')
    }
    if ($env:ProgramFiles) { $bases += $env:ProgramFiles }
    if (${env:ProgramFiles(x86)}) { $bases += ${env:ProgramFiles(x86)} }
    foreach ($base in $bases) {
        if (-not (Test-Path -LiteralPath $base)) { continue }
        $matches = @(Get-ChildItem -LiteralPath $base -Directory -ErrorAction SilentlyContinue |
            Where-Object { $_.Name -like 'Python3*' -or $_.Name -like 'pythoncore-*' } |
            Sort-Object Name -Descending)
        foreach ($match in $matches) {
            $dirs += $match.FullName
            $scriptsDir = Join-Path $match.FullName 'Scripts'
            if (Test-Path -LiteralPath $scriptsDir) { $dirs += $scriptsDir }
        }
    }
    return $dirs
}

function Refresh-ProcessPath {
    $machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $extra = @(Get-PythonCandidateDirs) + @(
        (Join-Path $env:LOCALAPPDATA 'Programs\CMake\bin'),
        (Join-Path $env:ProgramFiles 'CMake\bin'),
        (Join-Path ${env:ProgramFiles(x86)} 'CMake\bin'),
        (Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Links'),
        (Join-Path $env:ProgramFiles 'Git\cmd'),
        (Join-Path $env:ProgramFiles 'Git\bin'),
        (Join-Path ${env:ProgramFiles(x86)} 'Git\cmd'),
        (Join-Path ${env:ProgramFiles(x86)} 'Git\bin'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Git\cmd'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Git\bin'),
        (Join-Path $env:USERPROFILE '.cargo\bin')
    )
    $validExtra = @($extra | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
    $base = @("$machinePath;$userPath" -split ';' | Where-Object { $_ })
    $combined = @()
    $seen = @{}
    foreach ($entry in ($validExtra + $base)) {
        $clean = $entry.Trim().Trim('"').TrimEnd('\', '/')
        if (-not $clean) { continue }
        if ($clean -match '(?i)\\Git\\usr\\bin$') { continue }
        $key = $clean.ToLowerInvariant()
        if (-not $seen.ContainsKey($key)) {
            $seen[$key] = $true
            $combined += $clean
        }
    }
    $env:Path = $combined -join ';'
}

function Get-Winget {
    $command = Get-Command 'winget.exe' -ErrorAction SilentlyContinue
    if (-not $command) {
        throw 'Windows Package Manager (winget) was not found. Install or update App Installer from https://aka.ms/getwinget, then rerun this script.'
    }
    return $command.Source
}

function Install-WingetPackage([string]$Id, [string]$Override = '') {
    if (-not $script:Winget) { $script:Winget = Get-Winget }
    Write-Step "Installing $Id (unattended)"
    $arguments = @('install', '--exact', '--id', $Id, '--source', 'winget', '--silent', '--accept-source-agreements', '--accept-package-agreements')
    if ($Override) { $arguments += @('--override', $Override) }
    & $script:Winget @arguments
    $exitCode = $LASTEXITCODE
    if ($exitCode -eq -1978335189) {
        # 0x8A15002B: already registered without an upgrade; repair/reinstall so PATH & files are present.
        Write-Host "$Id is registered as installed, but winget found no upgrade; repairing." -ForegroundColor Yellow
        $forceArguments = @($arguments) + @('--force')
        & $script:Winget @forceArguments
        $exitCode = $LASTEXITCODE
    }
    if ($exitCode -eq 3010) {
        Write-Host "$Id installed (exit code 3010: Windows requested a reboot; continuing)." -ForegroundColor Yellow
        return
    }
    if ($exitCode -ne 0) {
        throw "winget failed to install $Id (exit code $exitCode). Approve any Windows UAC prompt and retry."
    }
}

function Find-CMakeExecutable {
    $command = Get-Command 'cmake.exe' -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $wingetLinks = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Links'
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\CMake\bin\cmake.exe'),
        (Join-Path $env:ProgramFiles 'CMake\bin\cmake.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'CMake\bin\cmake.exe'),
        (Join-Path $wingetLinks 'cmake.exe')
    )
    $wingetPackages = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages'
    if (Test-Path -LiteralPath $wingetPackages) {
        foreach ($package in @(Get-ChildItem -LiteralPath $wingetPackages -Directory -Filter 'Kitware.CMake*' -ErrorAction SilentlyContinue)) {
            foreach ($match in @(Get-ChildItem -LiteralPath $package.FullName -File -Filter 'cmake.exe' -Recurse -ErrorAction SilentlyContinue)) {
                $candidates += $match.FullName
            }
        }
    }
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path -LiteralPath $candidate)) { return $candidate }
    }
    return $null
}

function Test-CMake321 {
    $cmake = Find-CMakeExecutable
    if (-not $cmake) { return $false }
    $cmakeDir = Split-Path -Parent $cmake
    if (($env:Path -split ';') -notcontains $cmakeDir) { $env:Path = "$cmakeDir;$env:Path" }
    $text = & $cmake --version 2>$null | Select-Object -First 1
    if ($text -notmatch 'cmake version (\d+)\.(\d+)') { return $false }
    $major = [int]$Matches[1]
    $minor = [int]$Matches[2]
    $ok = ($major -gt 3) -or (($major -eq 3) -and ($minor -ge 21))
    if ($ok) { $script:CMakeExecutable = $cmake }
    return $ok
}

function Test-Python311 {
    $script:PythonExecutable = $null
    $check = 'import sys; print(sys.executable); raise SystemExit(0 if sys.version_info >= (3, 11) else 1)'
    $launcher = Get-Command 'py.exe' -ErrorAction SilentlyContinue
    if ($launcher -and $launcher.Source -and $launcher.Source -notmatch '(?i)\\WindowsApps\\') {
        try {
            $pythonPath = & $launcher.Source -3 -c $check 2>$null
            if ($LASTEXITCODE -eq 0 -and $pythonPath) {
                $script:PythonExecutable = ([string]($pythonPath | Select-Object -Last 1)).Trim()
                return $true
            }
        } catch {}
    }
    foreach ($name in @('python.exe', 'python3.exe')) {
        $command = Get-Command $name -ErrorAction SilentlyContinue
        if (-not $command -or -not $command.Source) { continue }
        if ($command.Source -match '(?i)\\WindowsApps\\') { continue }
        try {
            $pythonPath = & $command.Source -c $check 2>$null
            if ($LASTEXITCODE -eq 0 -and $pythonPath) {
                $script:PythonExecutable = ([string]($pythonPath | Select-Object -Last 1)).Trim()
                return $true
            }
        } catch {}
    }
    foreach ($dir in @(Get-PythonCandidateDirs)) {
        $candidate = Join-Path $dir 'python.exe'
        if (-not (Test-Path -LiteralPath $candidate)) { continue }
        try {
            $pythonPath = & $candidate -c $check 2>$null
            if ($LASTEXITCODE -eq 0 -and $pythonPath) {
                $script:PythonExecutable = ([string]($pythonPath | Select-Object -Last 1)).Trim()
                return $true
            }
        } catch {}
    }
    return $false
}

function Test-GitAndBash {
    $git = Get-Command 'git.exe' -ErrorAction SilentlyContinue
    if (-not $git) { return $false }
    $candidates = @(
        (Join-Path $env:ProgramFiles 'Git\bin\bash.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Git\bin\bash.exe'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Git\bin\bash.exe')
    )
    foreach ($path in $candidates) {
        if (Test-Path -LiteralPath $path) { return $true }
    }
    return [bool](Get-Command 'bash.exe' -ErrorAction SilentlyContinue)
}

function Find-VsWhere {
    $paths = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\Installer\vswhere.exe')
    )
    foreach ($path in $paths) { if (Test-Path -LiteralPath $path) { return $path } }
    $command = Get-Command 'vswhere.exe' -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    return $null
}

function Get-VsCppInstallation {
    $vswhere = Find-VsWhere
    if (-not $vswhere) { return $null }
    $installation = & $vswhere -latest -products '*' -requires 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64' -property installationPath 2>$null
    if ($LASTEXITCODE -ne 0 -or -not $installation) { return $null }
    $devCmd = Join-Path $installation 'Common7\Tools\VsDevCmd.bat'
    if (Test-Path -LiteralPath $devCmd) { return $installation }
    return $null
}

function Install-VsCppWorkload {
    $vswhere = Find-VsWhere
    $existing = $null
    if ($vswhere) {
        $existing = & $vswhere -latest -products '*' -property installationPath 2>$null
    }
    if ($existing) {
        $installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vs_installer.exe'
        if (Test-Path -LiteralPath $installer) {
            Write-Step 'Adding the C++ x64 workload to the existing Visual Studio installation'
            & $installer modify --installPath $existing --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --quiet --wait
            if ($LASTEXITCODE -eq 0) { return }
        }
    }
    Install-WingetPackage 'Microsoft.VisualStudio.2022.BuildTools' '--wait --quiet --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended'
}

function Find-ExistingQt6MsvcKit {
    $bases = @('C:\Qt', 'D:\Qt', 'E:\Qt')
    if ($env:USERPROFILE) { $bases += (Join-Path $env:USERPROFILE 'Qt') }
    if ($env:LOCALAPPDATA) { $bases += (Join-Path $env:LOCALAPPDATA 'Qt') }
    if ($QtInstallDir) { $bases = @($QtInstallDir) + $bases }

    $found = @()
    foreach ($base in ($bases | Select-Object -Unique)) {
        if (-not $base -or -not (Test-Path -LiteralPath $base)) { continue }
        foreach ($verDir in @(Get-ChildItem -LiteralPath $base -Directory -Filter '6.*' -ErrorAction SilentlyContinue)) {
            foreach ($kitDir in @(Get-ChildItem -LiteralPath $verDir.FullName -Directory -Filter 'msvc*_64' -ErrorAction SilentlyContinue)) {
                $qt6Cfg = Join-Path $kitDir.FullName 'lib\cmake\Qt6\Qt6Config.cmake'
                $mmCfg = Join-Path $kitDir.FullName 'lib\cmake\Qt6Multimedia\Qt6MultimediaConfig.cmake'
                $wsCfg = Join-Path $kitDir.FullName 'lib\cmake\Qt6WebSockets\Qt6WebSocketsConfig.cmake'
                if ((Test-Path -LiteralPath $qt6Cfg) -and (Test-Path -LiteralPath $mmCfg) -and (Test-Path -LiteralPath $wsCfg)) {
                    $found += $kitDir.FullName
                }
            }
        }
    }
    if ($found.Count -gt 0) {
        return ($found | Sort-Object -Descending | Select-Object -First 1)
    }
    return $null
}

function Resolve-WritableQtInstallDir {
    if ($QtInstallDir) {
        New-Item -ItemType Directory -Path $QtInstallDir -Force | Out-Null
        return $QtInstallDir
    }
    $preferred = 'C:\Qt'
    try {
        New-Item -ItemType Directory -Path $preferred -Force -ErrorAction Stop | Out-Null
        $probe = Join-Path $preferred '.rr-write-test'
        Set-Content -Path $probe -Value '' -ErrorAction Stop
        Remove-Item -Path $probe -Force -ErrorAction SilentlyContinue
        return $preferred
    } catch {
        $fallback = Join-Path $env:LOCALAPPDATA 'Qt'
        New-Item -ItemType Directory -Path $fallback -Force | Out-Null
        return $fallback
    }
}

function Ensure-Qt6Msvc {
    $existing = Find-ExistingQt6MsvcKit
    if ($existing) {
        Write-Host "Already installed: Qt 6 MSVC kit ($existing) (skipping)"
        $script:QtKitPath = $existing
        return
    }
    if (-not $script:PythonExecutable) {
        throw 'Python 3.11+ is required to install Qt 6 automatically via aqtinstall.'
    }
    $targetRoot = Resolve-WritableQtInstallDir
    Write-Step "Installing Qt $QtVersion MSVC 2022 64-bit into $targetRoot (unattended via aqtinstall)"
    $venvRoot = Join-Path $env:LOCALAPPDATA 'RetroRoulette\aqt-venv'
    $venvPython = Join-Path $venvRoot 'Scripts\python.exe'
    if (-not (Test-Path -LiteralPath $venvPython)) {
        New-Item -ItemType Directory -Path (Split-Path -Parent $venvRoot) -Force | Out-Null
        & $script:PythonExecutable -m venv $venvRoot
        if ($LASTEXITCODE -ne 0) { throw 'Failed to create temporary Python venv for aqtinstall.' }
    }
    & $venvPython -m pip install --quiet --upgrade pip aqtinstall
    if ($LASTEXITCODE -ne 0) { throw 'Failed to install aqtinstall via pip.' }
    & $venvPython -m aqt install-qt windows desktop $QtVersion win64_msvc2022_64 -O $targetRoot -m qtmultimedia qtwebsockets qtshadertools
    if ($LASTEXITCODE -ne 0) {
        throw "aqtinstall could not install Qt $QtVersion win64_msvc2022_64."
    }
    $installedKit = Join-Path $targetRoot "$QtVersion\msvc2022_64"
    $qt6Cfg = Join-Path $installedKit 'lib\cmake\Qt6\Qt6Config.cmake'
    if (-not (Test-Path -LiteralPath $qt6Cfg)) {
        throw "Qt installation completed, but $qt6Cfg was not found."
    }
    $script:QtKitPath = $installedKit
    Write-Host "Installed Qt 6 MSVC kit: $installedKit" -ForegroundColor Green
}

function Resolve-RepoRoot {
    if ($script:ScriptFilePath) {
        $candidate = Split-Path -Parent (Split-Path -Parent $script:ScriptFilePath)
        if (Test-Path -LiteralPath (Join-Path $candidate 'CMakeLists.txt')) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    $cwd = (Get-Location).Path
    if (Test-Path -LiteralPath (Join-Path $cwd 'CMakeLists.txt')) {
        return $cwd
    }
    if (-not $InstallDir) {
        $InstallDir = Join-Path $env:USERPROFILE 'retro-roulette'
    }
    $gitCmd = Get-Command 'git.exe' -ErrorAction Stop
    if (Test-Path -LiteralPath (Join-Path $InstallDir 'CMakeLists.txt')) {
        return (Resolve-Path -LiteralPath $InstallDir).Path
    }
    if ((Test-Path -LiteralPath $InstallDir) -and (@(Get-ChildItem -LiteralPath $InstallDir -Force).Count -gt 0)) {
        throw "Target directory $InstallDir already exists and is not a Retro Roulette checkout. Pass -InstallDir to choose another folder."
    }
    Write-Step "Cloning Retro Roulette (with submodules) into $InstallDir"
    & $gitCmd.Source clone --recurse-submodules $RepoUrl $InstallDir
    if ($LASTEXITCODE -ne 0) { throw 'git clone failed.' }
    return (Resolve-Path -LiteralPath $InstallDir).Path
}

function Test-SubmodulesReady([string]$RepoRoot) {
    $markers = @(
        'third_party\nesrecomp\runner\cyc\project\CMakeLists.txt',
        'third_party\nesrecomp\lib\recomp-net\CMakeLists.txt',
        'third_party\nesrecomp\lib\retcomm-rbengine\CMakeLists.txt',
        'third_party\snesrecomp\runner\runner.cmake',
        'third_party\snesrecomp\lib\recomp-net\CMakeLists.txt',
        'third_party\snesrecomp\lib\retcomm-rbengine\CMakeLists.txt',
        'third_party\segagenesisrecomp\cmake\GenesisRecompRunner.cmake',
        'third_party\segagenesisrecomp\external\m68k-recomp-core\CMakeLists.txt',
        'third_party\segagenesisrecomp\external\z80-recomp-core\CMakeLists.txt',
        'third_party\segagenesisrecomp\external\rbengine\CMakeLists.txt',
        'third_party\segagenesisrecomp\external\recomp-net\CMakeLists.txt',
        'third_party\segagenesisrecomp\external\shared-cores\sega-psg-core\CMakeLists.txt',
        'third_party\sonicthehedgehogrecomp\CMakeLists.txt',
        'third_party\sonicthehedgehogrecomp\recomp-ui\CMakeLists.txt',
        'third_party\sonicthehedgehogrecomp\segagenesisrecomp\cmake\GenesisRecompRunner.cmake',
        'third_party\sonicthehedgehogrecomp\segagenesisrecomp\external\m68k-recomp-core\CMakeLists.txt',
        'third_party\sonicthehedgehogrecomp\segagenesisrecomp\external\z80-recomp-core\CMakeLists.txt',
        'third_party\sonicthehedgehogrecomp\segagenesisrecomp\external\rbengine\CMakeLists.txt',
        'third_party\sonicthehedgehogrecomp\segagenesisrecomp\external\recomp-net\CMakeLists.txt',
        'third_party\sonicthehedgehog2recomp\CMakeLists.txt',
        'third_party\sonicthehedgehog2recomp\recomp-ui\CMakeLists.txt',
        'third_party\sonicthehedgehog2recomp\segagenesisrecomp\cmake\GenesisRecompRunner.cmake',
        'third_party\sonicthehedgehog2recomp\segagenesisrecomp\external\m68k-recomp-core\CMakeLists.txt',
        'third_party\sonicthehedgehog2recomp\segagenesisrecomp\external\z80-recomp-core\CMakeLists.txt',
        'third_party\sonicthehedgehog2recomp\segagenesisrecomp\external\rbengine\CMakeLists.txt',
        'third_party\sonicthehedgehog2recomp\segagenesisrecomp\external\recomp-net\CMakeLists.txt',
        'third_party\sonic3andknucklesrecomp\CMakeLists.txt',
        'third_party\sonic3andknucklesrecomp\recomp-ui\CMakeLists.txt',
        'third_party\sonic3andknucklesrecomp\segagenesisrecomp\cmake\GenesisRecompRunner.cmake',
        'third_party\sonic3andknucklesrecomp\segagenesisrecomp\external\m68k-recomp-core\CMakeLists.txt',
        'third_party\sonic3andknucklesrecomp\segagenesisrecomp\external\z80-recomp-core\CMakeLists.txt',
        'third_party\sonic3andknucklesrecomp\segagenesisrecomp\external\rbengine\CMakeLists.txt',
        'third_party\sonic3andknucklesrecomp\segagenesisrecomp\external\recomp-net\CMakeLists.txt'
    )
    foreach ($rel in $markers) {
        if (-not (Test-Path -LiteralPath (Join-Path $RepoRoot $rel))) { return $false }
    }
    return $true
}

function Initialize-NestedSubmodules([string]$GitExe, [string]$SubTarget, [string[]]$Nested) {
    if ($null -eq $Nested) {
        & $GitExe -C $SubTarget submodule update --init --recursive
        if ($LASTEXITCODE -ne 0) { throw "git submodule update in $SubTarget failed." }
        return
    }
    if ($Nested -contains 'segagenesisrecomp') {
        & $GitExe -C $SubTarget submodule update --init -- @($Nested)
        if ($LASTEXITCODE -ne 0) { throw "git submodule update in $SubTarget failed." }
        $engineDir = Join-Path $SubTarget 'segagenesisrecomp'
        & $GitExe -C $engineDir submodule update --init --recursive -- external
        if ($LASTEXITCODE -ne 0) { throw "git submodule update in $engineDir failed." }
        return
    }
    & $GitExe -C $SubTarget submodule update --init --recursive -- @($Nested)
    if ($LASTEXITCODE -ne 0) { throw "git submodule update in $SubTarget failed." }
}

function Ensure-Submodules([string]$RepoRoot) {
    if (Test-SubmodulesReady -RepoRoot $RepoRoot) {
        Write-Host 'Already initialized: recompilation submodules (skipping)'
        return
    }
    Write-Step 'Initializing NESRecomp, SNESRecomp, and Genesis/Sonic submodules'
    $gitExe = (Get-Command 'git.exe' -ErrorAction Stop).Source
    if (Test-Path -LiteralPath (Join-Path $RepoRoot '.git')) {
        & $gitExe -C $RepoRoot submodule update --init --recursive third_party/nesrecomp third_party/snesrecomp
        if ($LASTEXITCODE -ne 0) { throw 'git submodule update (nesrecomp/snesrecomp) failed.' }
        $genesisSubmodules = @(
            @{ Path = 'third_party/segagenesisrecomp'; Nested = @('external') },
            @{ Path = 'third_party/sonicthehedgehogrecomp'; Nested = @('recomp-ui', 'segagenesisrecomp') },
            @{ Path = 'third_party/sonicthehedgehog2recomp'; Nested = @('recomp-ui', 'segagenesisrecomp') },
            @{ Path = 'third_party/sonic3andknucklesrecomp'; Nested = @('recomp-ui', 'segagenesisrecomp') }
        )
        foreach ($g in $genesisSubmodules) {
            & $gitExe -C $RepoRoot submodule update --init $g.Path
            if ($LASTEXITCODE -ne 0) { throw "git submodule update --init $($g.Path) failed." }
            $subTarget = Join-Path $RepoRoot $g.Path
            Initialize-NestedSubmodules -GitExe $gitExe -SubTarget $subTarget -Nested $g.Nested
        }
        return
    }
    # GitHub source ZIPs omit .git metadata; fetch the pinned public submodule repos directly.
    $cmakeText = Get-Content -LiteralPath (Join-Path $RepoRoot 'CMakeLists.txt') -Raw -Encoding UTF8
    $nesRef = if ($cmakeText -match 'set\s*\(\s*RR_NESRECOMP_REF\s+"([0-9a-fA-F]{40})"') { $Matches[1] } else { '4f11ad150189d78709a3da2893e19a0045edcd6c' }
    $snesRef = if ($cmakeText -match 'set\s*\(\s*RR_SNESRECOMP_REF\s+"([0-9a-fA-F]{40})"') { $Matches[1] } else { '80a41241e39bfffd384506fbe7ca65b386e03050' }
    $genesisRef = if ($cmakeText -match 'set\s*\(\s*RR_SEGAGENESISRECOMP_REF\s+"([0-9a-fA-F]{40})"') { $Matches[1] } else { 'eec3e7b36af5a17d52b03c9a36b86f5bf93d026b' }
    $sonic1Ref = if ($cmakeText -match 'set\s*\(\s*RR_SONIC1RECOMP_REF\s+"([0-9a-fA-F]{40})"') { $Matches[1] } else { 'a405e78fc0cfb84359cfce62c59b45782d8d4f1d' }
    $sonic2Ref = if ($cmakeText -match 'set\s*\(\s*RR_SONIC2RECOMP_REF\s+"([0-9a-fA-F]{40})"') { $Matches[1] } else { '7278237add61a313dac6e9c7472252471e93b7b2' }
    $sonic3kRef = if ($cmakeText -match 'set\s*\(\s*RR_SONIC3KRECOMP_REF\s+"([0-9a-fA-F]{40})"') { $Matches[1] } else { '5f15cf16e3f13bda3ebd1fa8484e636544c22166' }
    $specs = @(
        @{ Path = 'third_party\nesrecomp'; Url = 'https://github.com/mstan/nesrecomp.git'; Ref = $nesRef; Nested = $null },
        @{ Path = 'third_party\snesrecomp'; Url = 'https://github.com/RetroPortingToolKit/snesrecomp.git'; Ref = $snesRef; Nested = $null },
        @{ Path = 'third_party\segagenesisrecomp'; Url = 'https://github.com/mstan/segagenesisrecomp.git'; Ref = $genesisRef; Nested = @('external') },
        @{ Path = 'third_party\sonicthehedgehogrecomp'; Url = 'https://github.com/mstan/SonicTheHedgehogRecomp.git'; Ref = $sonic1Ref; Nested = @('recomp-ui', 'segagenesisrecomp') },
        @{ Path = 'third_party\sonicthehedgehog2recomp'; Url = 'https://github.com/mstan/SonicTheHedgehog2Recomp.git'; Ref = $sonic2Ref; Nested = @('recomp-ui', 'segagenesisrecomp') },
        @{ Path = 'third_party\sonic3andknucklesrecomp'; Url = 'https://github.com/mstan/sonic3andknucklesrecomp.git'; Ref = $sonic3kRef; Nested = @('recomp-ui', 'segagenesisrecomp') }
    )
    foreach ($spec in $specs) {
        $target = Join-Path $RepoRoot $spec.Path
        if (-not (Test-Path -LiteralPath (Join-Path $target '.git'))) {
            if (Test-Path -LiteralPath $target) { Remove-Item -LiteralPath $target -Recurse -Force }
            New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
            & $gitExe clone $spec.Url $target
            if ($LASTEXITCODE -ne 0) { throw "git clone $($spec.Url) failed." }
        }
        & $gitExe -C $target checkout $spec.Ref
        if ($LASTEXITCODE -ne 0) { throw "git checkout $($spec.Ref) in $($spec.Path) failed." }
        Initialize-NestedSubmodules -GitExe $gitExe -SubTarget $target -Nested $spec.Nested
    }
}

try {
    Write-Host 'Retro Roulette Windows unattended setup' -ForegroundColor Green
    Refresh-ProcessPath

    if (Test-GitAndBash) {
        Write-Host "Already installed: Git ($((Get-Command 'git.exe').Source)) (skipping)"
    } else {
        Install-WingetPackage 'Git.Git'
        Refresh-ProcessPath
        if (-not (Test-GitAndBash)) { throw 'Git for Windows (with Git Bash) is still unavailable.' }
    }

    if (Test-CMake321) {
        Write-Host "Already installed: CMake ($script:CMakeExecutable) (skipping)"
    } else {
        Install-WingetPackage 'Kitware.CMake'
        Refresh-ProcessPath
        if (-not (Test-CMake321)) { throw 'CMake 3.21 or newer is still unavailable.' }
    }

    if (Test-Python311) {
        Write-Host "Already installed: Python ($script:PythonExecutable) (skipping)"
    } else {
        Install-WingetPackage 'Python.Python.3.13'
        Refresh-ProcessPath
        if (-not (Test-Python311)) { throw 'Python 3.11 or newer is still unavailable.' }
    }

    $vsInstall = Get-VsCppInstallation
    if ($vsInstall) {
        Write-Host "Already installed: Visual Studio C++ Build Tools ($vsInstall) (skipping)"
    } else {
        Install-VsCppWorkload
        $vsInstall = Get-VsCppInstallation
        if (-not $vsInstall) { throw 'Visual Studio 2022 C++ x64 build tools are still unavailable.' }
    }

    if (-not $SkipSnesTools) {
        Refresh-ProcessPath
        $rustcCmd = Get-Command 'rustc.exe' -ErrorAction SilentlyContinue
        $cargoCmd = Get-Command 'cargo.exe' -ErrorAction SilentlyContinue
        $rustReady = $false
        if ($rustcCmd -and $cargoCmd) {
            $rustcVer = & $rustcCmd.Source --version 2>$null
            if ($LASTEXITCODE -eq 0 -and $rustcVer) {
                $rustReady = $true
                Write-Host "Already installed: Rust ($rustcVer) (skipping)"
            }
        }
        if (-not $rustReady) {
            if (-not $rustcCmd -or -not $cargoCmd) {
                Install-WingetPackage 'Rustlang.Rustup'
                Refresh-ProcessPath
            }
            $rustup = Get-Command 'rustup.exe' -ErrorAction SilentlyContinue
            if (-not $rustup) { throw 'Rustup was installed but rustup.exe was not found on PATH.' }
            Write-Step 'Ensuring stable Rust toolchain'
            & $rustup.Source toolchain install stable --profile minimal
            if ($LASTEXITCODE -ne 0) { throw "rustup toolchain install failed (exit code $LASTEXITCODE)." }
            & $rustup.Source default stable
            if ($LASTEXITCODE -ne 0) { throw "rustup default stable failed (exit code $LASTEXITCODE)." }
        }
    }

    if ($RuntimeOnly) {
        Write-Host "`nAll Windows native-game build prerequisites are installed." -ForegroundColor Green
        return
    }

    if (-not $SkipQt) {
        Ensure-Qt6Msvc
    }

    if ($ToolsOnly) {
        Write-Host "`nAll Windows build prerequisites (including Qt 6) are installed." -ForegroundColor Green
        return
    }

    $repoRoot = Resolve-RepoRoot
    Ensure-Submodules -RepoRoot $repoRoot

    if ($SkipBuild) {
        Write-Host "`nSetup complete in $repoRoot (build skipped via -SkipBuild)." -ForegroundColor Green
        return
    }

    Write-Step 'Building and deploying Retro Roulette'
    $buildArgs = @(
        (Join-Path $repoRoot 'scripts\build.py'),
        '--target', 'native'
    )
    if ($script:QtKitPath) {
        $buildArgs += @('--qt-root', $script:QtKitPath)
    }
    Push-Location $repoRoot
    try {
        & $script:PythonExecutable @buildArgs
        if ($LASTEXITCODE -ne 0) { throw "scripts/build.py exited with status $LASTEXITCODE." }
    } finally {
        Pop-Location
    }

    $deployedExe = Join-Path $repoRoot 'build-all\windows-native\dist\bin\retro-roulette.exe'
    $rawExe = Join-Path $repoRoot 'build-all\windows-native\retro-roulette.exe'
    $qtKit = if ($script:QtKitPath) { $script:QtKitPath } else { Find-ExistingQt6MsvcKit }
    if ($qtKit) {
        $qtBinDir = Join-Path $qtKit 'bin'
        $qtPluginsDir = Join-Path $qtKit 'plugins'
        $windeployqt = Join-Path $qtBinDir 'windeployqt.exe'
        $requiredQtDlls = @('Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Network.dll', 'Qt6Multimedia.dll', 'Qt6WebSockets.dll')
        foreach ($targetExe in @($deployedExe, $rawExe)) {
            if (-not (Test-Path -LiteralPath $targetExe)) { continue }
            $targetDir = Split-Path -Parent $targetExe
            $missingDll = $false
            foreach ($dll in $requiredQtDlls) {
                if (-not (Test-Path -LiteralPath (Join-Path $targetDir $dll))) {
                    $missingDll = $true
                    break
                }
            }
            if ($missingDll -or -not (Test-Path -LiteralPath (Join-Path $targetDir 'platforms\qwindows.dll'))) {
                if (Test-Path -LiteralPath $windeployqt) {
                    Write-Step "Deploying Qt 6 DLLs alongside $targetExe"
                    & $windeployqt --release --no-translations --compiler-runtime $targetExe
                }
                foreach ($dll in $requiredQtDlls) {
                    $srcDll = Join-Path $qtBinDir $dll
                    $dstDll = Join-Path $targetDir $dll
                    if ((-not (Test-Path -LiteralPath $dstDll)) -and (Test-Path -LiteralPath $srcDll)) {
                        Copy-Item -LiteralPath $srcDll -Destination $dstDll -Force
                    }
                }
                foreach ($pluginSubdir in @('platforms', 'multimedia', 'tls', 'styles', 'imageformats')) {
                    $srcPluginDir = Join-Path $qtPluginsDir $pluginSubdir
                    $dstPluginDir = Join-Path $targetDir $pluginSubdir
                    if (-not (Test-Path -LiteralPath $srcPluginDir)) { continue }
                    if (-not (Test-Path -LiteralPath $dstPluginDir)) {
                        New-Item -ItemType Directory -Path $dstPluginDir -Force | Out-Null
                    }
                    foreach ($pluginDll in @(Get-ChildItem -LiteralPath $srcPluginDir -File -Filter '*.dll' -ErrorAction SilentlyContinue)) {
                        if ($pluginDll.BaseName -like '*d') {
                            $releaseSibling = Join-Path $srcPluginDir ($pluginDll.BaseName.Substring(0, $pluginDll.BaseName.Length - 1) + '.dll')
                            if (Test-Path -LiteralPath $releaseSibling) { continue }
                        }
                        $dstPlugin = Join-Path $dstPluginDir $pluginDll.Name
                        if (-not (Test-Path -LiteralPath $dstPlugin)) {
                            Copy-Item -LiteralPath $pluginDll.FullName -Destination $dstPlugin -Force
                        }
                    }
                }
            }
        }
    }

    Write-Host "`nRetro Roulette is installed and built!" -ForegroundColor Green
    if (Test-Path -LiteralPath $deployedExe) {
        Write-Host "Runnable launcher (with Qt6 DLLs deployed): $deployedExe" -ForegroundColor Cyan
        if ($Launch) {
            Start-Process -FilePath $deployedExe
        }
    } elseif (Test-Path -LiteralPath $rawExe) {
        Write-Host "Runnable launcher: $rawExe" -ForegroundColor Cyan
        if ($Launch) {
            Start-Process -FilePath $rawExe
        }
    }
}
catch {
    Write-Host "`nWindows setup failed: $($_.Exception.Message)" -ForegroundColor Red
    if ($PauseOnError) {
        [void](Read-Host 'Press Enter to close')
    }
    if ($script:ScriptFilePath) { exit 1 }
    throw
}
