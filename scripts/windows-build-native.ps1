[CmdletBinding()]
param(
    [string]$Launcher,
    [string]$GameId,
    [switch]$BuildAll,
    [switch]$IncludeSnes,
    [switch]$IncludeGenesis,
    [switch]$DecompileOnly,
    [switch]$SetupOnly
)

$ErrorActionPreference = 'Stop'
$script:Winget = $null
$script:PythonExecutable = $null
$script:CMakeExecutable = $null
$script:TranscriptStarted = $false
$logDirectory = Join-Path $env:LOCALAPPDATA 'RetroRoulette\RetroRoulette'
$script:TranscriptPath = Join-Path $logDirectory 'windows-native-build.log'
try {
    New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null
    Start-Transcript -Path $script:TranscriptPath -Append | Out-Null
    $script:TranscriptStarted = $true
    Write-Host "Native build setup transcript: $script:TranscriptPath"
} catch {
    Write-Warning "Could not start the native-build transcript: $($_.Exception.Message)"
}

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
        (Join-Path $env:LOCALAPPDATA 'Programs\Git\cmd'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Git\bin'),
        (Join-Path $env:USERPROFILE '.cargo\bin')
    )
    $validExtra = @($extra | Where-Object { $_ -and (Test-Path -LiteralPath $_) })
    $base = @("$machinePath;$userPath" -split ';' | Where-Object { $_ })
    $combined = $validExtra + $base
    $env:Path = ($combined | Select-Object -Unique) -join ';'
}

function Get-Winget {
    $command = Get-Command 'winget.exe' -ErrorAction SilentlyContinue
    if (-not $command) {
        throw 'Windows Package Manager (winget) was not found. Install or update App Installer from https://aka.ms/getwinget, then click BUILD NATIVE again.'
    }
    return $command.Source
}

function Install-WingetPackage([string]$Id, [string]$Override = '') {
    Write-Step "Installing $Id (one-time setup; this can take a while)"
    $arguments = @('install', '--exact', '--id', $Id, '--silent', '--accept-source-agreements', '--accept-package-agreements')
    if ($Override) { $arguments += @('--override', $Override) }
    & $script:Winget @arguments
    $exitCode = $LASTEXITCODE
    if ($exitCode -eq -1978335189) {
        # 0x8A15002B: winget found an installed package but no newer version.
        # Retry with --force because the installed app may be unregistered on PATH.
        Write-Host "$Id is registered as installed, but winget found no upgrade; retrying as a repair/reinstall." -ForegroundColor Yellow
        $forceArguments = @($arguments) + @('--force')
        & $script:Winget @forceArguments
        $exitCode = $LASTEXITCODE
    }
    if ($exitCode -eq 3010) {
        Write-Host "$Id installed (exit code 3010: Windows requested a reboot, continuing if tools are ready)." -ForegroundColor Yellow
        return
    }
    if ($exitCode -ne 0) {
        throw "winget could not install $Id (exit code $exitCode). Approve any Windows/UAC prompt, or use the official links in the Windows guide and retry."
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
        (Join-Path $wingetLinks 'cmake.exe'),
        (Join-Path $wingetLinks 'cmake')
    )
    $wingetPackages = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages'
    if (Test-Path -LiteralPath $wingetPackages) {
        foreach ($package in @(Get-ChildItem -LiteralPath $wingetPackages -Directory -Filter 'Kitware.CMake*' -ErrorAction SilentlyContinue)) {
            foreach ($match in @(Get-ChildItem -LiteralPath $package.FullName -File -Filter 'cmake.exe' -Recurse -ErrorAction SilentlyContinue)) {
                $candidates += $match.FullName
            }
        }
    }
    foreach ($key in @(
        'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*',
        'HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*',
        'HKLM:\Software\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\*'
    )) {
        foreach ($entry in @(Get-ItemProperty -Path $key -ErrorAction SilentlyContinue | Where-Object { $_.DisplayName -match '^CMake( |$)' })) {
            $installLocation = [string]$entry.InstallLocation
            if ($installLocation) {
                $candidates += (Join-Path $installLocation 'bin\cmake.exe')
                $candidates += (Join-Path $installLocation 'cmake.exe')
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
    $cmakeDirectory = Split-Path -Parent $cmake
    if (($env:Path -split ';') -notcontains $cmakeDirectory) { $env:Path = "$cmakeDirectory;$env:Path" }
    $text = & $cmake --version 2>$null | Select-Object -First 1
    if ($text -notmatch 'cmake version (\d+)\.(\d+)') { return $false }
    $major = [int]$Matches[1]
    $minor = [int]$Matches[2]
    return ($major -gt 3) -or (($major -eq 3) -and ($minor -ge 21))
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
        } catch {
            Write-Host "Python launcher check failed; continuing with direct Python checks: $($_.Exception.Message)" -ForegroundColor Yellow
        }
    }
    foreach ($name in @('python.exe', 'python3.exe')) {
        $command = Get-Command $name -ErrorAction SilentlyContinue
        if (-not $command -or -not $command.Source) { continue }
        if ($command.Source -match '(?i)\\WindowsApps\\') {
            Write-Host "Ignoring the Microsoft Store execution alias at $($command.Source)." -ForegroundColor Yellow
            continue
        }
        try {
            $pythonPath = & $command.Source -c $check 2>$null
            if ($LASTEXITCODE -eq 0 -and $pythonPath) {
                $script:PythonExecutable = ([string]($pythonPath | Select-Object -Last 1)).Trim()
                return $true
            }
        } catch {
            Write-Host "Python check for $($command.Source) failed: $($_.Exception.Message)" -ForegroundColor Yellow
        }
    }
    return $false
}

function Find-VsWhere {
    $paths = @(
        (Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'),
        (Join-Path $env:ProgramFiles 'Microsoft Visual Studio\Installer\vswhere.exe')
    )
    foreach ($path in $paths) { if (Test-Path $path) { return $path } }
    $command = Get-Command 'vswhere.exe' -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    return $null
}

function Get-LatestVsInstallation {
    $vswhere = Find-VsWhere
    if (-not $vswhere) { return $null }
    $installation = & $vswhere -latest -products '*' -property installationPath 2>$null
    if ($LASTEXITCODE -ne 0 -or -not $installation) { return $null }
    return [string]$installation
}

function Get-VsCppInstallation {
    $vswhere = Find-VsWhere
    if (-not $vswhere) { return $null }
    $installation = & $vswhere -latest -products '*' -requires 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64' -property installationPath 2>$null
    if ($LASTEXITCODE -ne 0 -or -not $installation) { return $null }
    $devCmd = Join-Path $installation 'Common7\Tools\VsDevCmd.bat'
    if (Test-Path $devCmd) { return [PSCustomObject]@{ Root = $installation; DevCmd = $devCmd } }
    return $null
}

function Install-VsCppWorkload {
    $existing = Get-LatestVsInstallation
    if ($existing) {
        $installer = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vs_installer.exe'
        if (Test-Path $installer) {
            Write-Step 'Adding the C++ workload to the existing Visual Studio installation'
            & $installer modify --installPath $existing --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --quiet --wait
            if ($LASTEXITCODE -eq 0) { return }
            Write-Host 'Modifying the existing Visual Studio install failed; trying the Build Tools installer.' -ForegroundColor Yellow
        }
    }
    Install-WingetPackage 'Microsoft.VisualStudio.2022.BuildTools' '--wait --quiet --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended'
}

function Test-GitBash {
    $candidates = @(
        (Join-Path $env:ProgramFiles 'Git\bin\bash.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Git\bin\bash.exe'),
        (Join-Path $env:ProgramFiles 'Git\usr\bin\bash.exe'),
        (Join-Path ${env:ProgramFiles(x86)} 'Git\usr\bin\bash.exe'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Git\bin\bash.exe'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Git\usr\bin\bash.exe')
    )
    foreach ($path in $candidates) { if (Test-Path $path) { return $true } }
    $command = Get-Command 'bash.exe' -ErrorAction SilentlyContinue
    return [bool]$command
}

function Ensure-Prerequisites {
    $script:Winget = Get-Winget
    Refresh-ProcessPath

    if (-not (Test-CMake321)) {
        Install-WingetPackage 'Kitware.CMake'
    } else {
        Write-Host "Using CMake at $(Find-CMakeExecutable)"
    }
    Refresh-ProcessPath

    if (-not (Get-VsCppInstallation)) { Install-VsCppWorkload }

    if ($IncludeSnes -or $IncludeGenesis) {
        if (-not (Test-Python311)) { Install-WingetPackage 'Python.Python.3.13' }
        Refresh-ProcessPath
        if (-not (Test-GitBash)) { Install-WingetPackage 'Git.Git' }
        Refresh-ProcessPath
    }
    if ($IncludeSnes) {
        if (-not (Get-Command 'rustc.exe' -ErrorAction SilentlyContinue) -or
            -not (Get-Command 'cargo.exe' -ErrorAction SilentlyContinue)) {
            Install-WingetPackage 'Rustlang.Rustup'
        }
        Refresh-ProcessPath
        $rustup = Get-Command 'rustup.exe' -ErrorAction SilentlyContinue
        if (-not $rustup) { throw 'Rustup was installed but could not be found on PATH. Restart Windows, then retry BUILD NATIVE.' }
        & $rustup.Source toolchain install stable --profile minimal
        if ($LASTEXITCODE -ne 0) { throw "Rust stable setup failed (exit code $LASTEXITCODE)." }
        & $rustup.Source default stable
        if ($LASTEXITCODE -ne 0) { throw "Could not set the Rust stable toolchain (exit code $LASTEXITCODE)." }
    }

    Refresh-ProcessPath
    $cmakeExecutable = Find-CMakeExecutable
    if (-not $cmakeExecutable) { throw 'CMake was installed, but cmake.exe was not found in PATH, standard install folders, or WinGet package links.' }
    $script:CMakeExecutable = $cmakeExecutable
    Write-Host "Final CMake executable: $cmakeExecutable"
    if (-not (Test-CMake321)) { throw "CMake 3.21 or newer is still unavailable at $cmakeExecutable." }
    if (-not (Get-VsCppInstallation)) { throw 'Visual Studio C++ Build Tools were not detected after installation.' }
    if ($IncludeSnes -or $IncludeGenesis) {
        if (-not (Test-Python311)) { throw 'Python 3.11 or newer is still unavailable after installation.' }
        if (-not (Test-GitBash)) {
            throw 'Git for Windows is required for SNES and Genesis builds.'
        }
    }
    if ($IncludeSnes) {
        if (-not (Get-Command 'cargo.exe' -ErrorAction SilentlyContinue) -or
            -not (Get-Command 'rustc.exe' -ErrorAction SilentlyContinue)) {
            throw 'The Rust stable toolchain is required for SNES builds.'
        }
    }
}

function Start-NativeBuildWorker {
    param([string]$LauncherPath, [string]$VsDevCmdPath)
    $workerArguments = @('--native-build-worker')
    if ($BuildAll) { $workerArguments += '--build-native-all' }
    else { $workerArguments += @('--build-native-game', $GameId) }
    if ($DecompileOnly) { $workerArguments += '--native-decompile-only' }

    Write-Step 'Preparing the Visual Studio compiler environment'
    $commandLine = 'call "{0}" -no_logo -arch=amd64 -host_arch=amd64 && set' -f $VsDevCmdPath
    $environmentLines = & $env:ComSpec /d /s /c $commandLine
    $environmentExitCode = $LASTEXITCODE
    if ($environmentExitCode -ne 0) {
        throw "Visual Studio developer environment setup failed (exit code $environmentExitCode)."
    }
    foreach ($line in $environmentLines) {
        $separator = $line.IndexOf('=')
        if ($separator -le 0) { continue }
        $name = $line.Substring(0, $separator)
        $value = $line.Substring($separator + 1)
        [Environment]::SetEnvironmentVariable($name, $value, 'Process')
    }

    # Keep Visual Studio's linker ahead of Git for Windows. Git's usr/bin has
    # a Unix link.exe that otherwise shadows MSVC link.exe in Rust builds.
    $pythonPathEntries = @()
    $supplementalPathEntries = @()
    $gitRoots = @()
    if ($env:ProgramFiles) { $gitRoots += (Join-Path $env:ProgramFiles 'Git') }
    if (${env:ProgramFiles(x86)}) { $gitRoots += (Join-Path ${env:ProgramFiles(x86)} 'Git') }
    if ($env:LOCALAPPDATA) { $gitRoots += (Join-Path $env:LOCALAPPDATA 'Programs\Git') }
    foreach ($pythonDir in @(Get-PythonCandidateDirs)) {
        if (Test-Path -LiteralPath $pythonDir) { $pythonPathEntries += $pythonDir }
    }
    if ($script:CMakeExecutable -and (Test-Path -LiteralPath $script:CMakeExecutable)) {
        $cmakeDir = Split-Path -Parent $script:CMakeExecutable
        if ($cmakeDir) { $supplementalPathEntries += $cmakeDir }
    }
    foreach ($gitRoot in $gitRoots) {
        foreach ($suffix in @('cmd', 'bin')) {
            $candidate = Join-Path $gitRoot $suffix
            if (Test-Path -LiteralPath $candidate) { $supplementalPathEntries += $candidate }
        }
    }
    $gitUsrBinPaths = @($gitRoots | ForEach-Object { (Join-Path $_ 'usr\bin') -replace '[\\/]+$', '' })
    if ($env:USERPROFILE) {
        $cargoBin = Join-Path $env:USERPROFILE '.cargo\bin'
        if (Test-Path -LiteralPath $cargoBin) { $supplementalPathEntries += $cargoBin }
    }
    if ($script:PythonExecutable -and (Test-Path -LiteralPath $script:PythonExecutable)) {
        $pythonBin = Split-Path -Parent $script:PythonExecutable
        if ($pythonBin) { $pythonPathEntries = @($pythonBin) + $pythonPathEntries }
    }
    $vsPathEntries = @($env:Path -split ';' | Where-Object {
        $pathEntry = ($_.Trim().Trim('"') -replace '[\\/]+$', '')
        $_ -and ($gitUsrBinPaths -notcontains $pathEntry)
    })
    $env:Path = (@($pythonPathEntries + $vsPathEntries + $supplementalPathEntries) | Select-Object -Unique) -join ';'
    $cmakeTool = Get-Command 'cmake.exe' -ErrorAction SilentlyContinue
    if (-not $cmakeTool) {
        throw 'The build-worker PATH does not contain cmake.exe after preparing the Visual Studio environment.'
    }
    Write-Host ('Build worker tool cmake.exe: {0}' -f $cmakeTool.Source)
    if ($IncludeSnes -or $IncludeGenesis) {
        $reqTools = if ($IncludeSnes) { @('bash.exe', 'git.exe', 'cargo.exe', 'rustc.exe', 'python.exe') }
                    else { @('git.exe', 'python.exe') }
        foreach ($toolName in $reqTools) {
            $tool = Get-Command $toolName -ErrorAction SilentlyContinue
            if (-not $tool) {
                throw "The build-worker PATH does not contain $toolName after preparing the Visual Studio environment. Install the missing Git for Windows, Python, or Rust tool, then retry."
            }
            Write-Host ('Build worker tool {0}: {1}' -f $toolName, $tool.Source)
        }
    }

    Write-Step 'Opening a separate Retro Roulette build window'
    Write-Host 'The original launcher will stay open. Follow the new build window until the builds finish.'
    $worker = Start-Process -FilePath $LauncherPath -ArgumentList $workerArguments -PassThru
    if (-not $worker) { throw 'Windows could not start the Retro Roulette build worker.' }
    try {
        # Start-Process -Wait waits for the entire descendant process tree. MSBuild
        # may leave reusable worker nodes alive after CMake and the launcher have
        # finished, so wait only for the launcher worker PID instead.
        $worker.WaitForExit()
        $worker.Refresh()
        $workerExitCode = $worker.ExitCode
    } finally {
        $worker.Dispose()
    }
    Write-Host "Build worker exited with code $workerExitCode."
    return $workerExitCode
}

$success = $false
try {
    if (-not $SetupOnly) {
        if (-not $Launcher -or -not (Test-Path -LiteralPath $Launcher)) { throw "Retro Roulette launcher not found: $Launcher" }
        if ($BuildAll -eq (-not [string]::IsNullOrWhiteSpace($GameId))) {
            throw 'Internal request is invalid: specify either BuildAll or one GameId.'
        }
    }
    Write-Host 'Retro Roulette will install any missing native-build tools and then build your game(s).' -ForegroundColor Green
    Write-Host 'Visual Studio C++ tools are a large one-time download. Windows may ask you to approve their installer.' -ForegroundColor Yellow
    Ensure-Prerequisites
    $visualStudio = Get-VsCppInstallation
    if (-not $visualStudio) { throw 'Visual Studio Developer Command Prompt setup could not be located.' }
    if ($SetupOnly) {
        Write-Host "`nAll required Windows native-build tools are installed and ready." -ForegroundColor Green
        $success = $true
    } else {
        $launcherPath = (Resolve-Path -LiteralPath $Launcher).Path
        $exitCode = Start-NativeBuildWorker -LauncherPath $launcherPath -VsDevCmdPath $visualStudio.DevCmd
        if ($exitCode -ne 0) { throw "Retro Roulette native build did not complete successfully (exit code $exitCode). The original launcher remains open; see the per-user build logs." }
        Write-Host "`nAll requested native builds completed successfully. The original launcher remains open." -ForegroundColor Green
        $success = $true
    }
}
catch {
    Write-Host "`nNative build setup failed: $($_.Exception.Message)" -ForegroundColor Red
    Write-Host 'The original Retro Roulette launcher remains open.' -ForegroundColor Yellow
    Write-Host 'Official installers:' -ForegroundColor Yellow
    Write-Host '  CMake: https://cmake.org/download/'
    Write-Host '  Visual Studio C++ Build Tools: https://visualstudio.microsoft.com/visual-cpp-build-tools/'
    Write-Host '  Python: https://www.python.org/downloads/windows/'
    if ($IncludeSnes) {
        Write-Host '  Git for Windows: https://git-scm.com/download/win'
        Write-Host '  Rustup: https://rustup.rs/'
    }
}
if ($script:TranscriptStarted) { Stop-Transcript | Out-Null }
if (-not $success) { [void](Read-Host 'Setup/build failed. Press Enter to close this PowerShell window') }
