[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Launcher,
    [int]$WaitForProcessId = 0,
    [string]$GameId,
    [switch]$BuildAll,
    [switch]$IncludeSnes,
    [switch]$DecompileOnly
)

$ErrorActionPreference = 'Stop'
$script:Winget = $null
$script:TranscriptStarted = $false
$logDirectory = Join-Path $env:LOCALAPPDATA 'RetroRoulette\RetroRoulette'
try {
    New-Item -ItemType Directory -Path $logDirectory -Force | Out-Null
    Start-Transcript -Path (Join-Path $logDirectory 'windows-native-build.log') -Append | Out-Null
    $script:TranscriptStarted = $true
} catch {
    Write-Warning "Could not start the native-build transcript: $($_.Exception.Message)"
}

function Write-Step([string]$Message) {
    Write-Host "`n==> $Message" -ForegroundColor Cyan
}

function Refresh-ProcessPath {
    $machinePath = [Environment]::GetEnvironmentVariable('Path', 'Machine')
    $userPath = [Environment]::GetEnvironmentVariable('Path', 'User')
    $extra = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\Python\Python313'),
        (Join-Path $env:LOCALAPPDATA 'Programs\Python\Python313\Scripts'),
        (Join-Path $env:ProgramFiles 'Python313'),
        (Join-Path $env:ProgramFiles 'Python313\Scripts'),
        (Join-Path $env:ProgramFiles 'CMake\bin'),
        (Join-Path $env:ProgramFiles 'Git\cmd'),
        (Join-Path $env:ProgramFiles 'Git\bin'),
        (Join-Path $env:ProgramFiles 'Git\usr\bin'),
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
    if ($LASTEXITCODE -ne 0) {
        throw "winget could not install $Id (exit code $LASTEXITCODE). Approve any Windows/UAC prompt, or use the official links in the Windows guide and retry."
    }
}

function Test-CMake321 {
    $command = Get-Command 'cmake.exe' -ErrorAction SilentlyContinue
    if (-not $command) { return $false }
    $text = & $command.Source --version 2>$null | Select-Object -First 1
    if ($text -notmatch 'cmake version (\d+)\.(\d+)') { return $false }
    $major = [int]$Matches[1]
    $minor = [int]$Matches[2]
    return ($major -gt 3) -or (($major -eq 3) -and ($minor -ge 21))
}

function Test-Python311 {
    $check = 'import sys; raise SystemExit(0 if sys.version_info >= (3, 11) else 1)'
    $launcher = Get-Command 'py.exe' -ErrorAction SilentlyContinue
    if ($launcher) {
        & $launcher.Source -3 -c $check *> $null
        if ($LASTEXITCODE -eq 0) { return $true }
    }
    foreach ($name in @('python.exe', 'python3.exe')) {
        $command = Get-Command $name -ErrorAction SilentlyContinue
        if (-not $command) { continue }
        & $command.Source -c $check *> $null
        if ($LASTEXITCODE -eq 0) { return $true }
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

    if (-not (Test-CMake321)) { Install-WingetPackage 'Kitware.CMake' }
    Refresh-ProcessPath
    if (-not (Test-Python311)) { Install-WingetPackage 'Python.Python.3.13' }
    Refresh-ProcessPath

    if (-not (Get-VsCppInstallation)) { Install-VsCppWorkload }

    if ($IncludeSnes) {
        if (-not (Test-GitBash)) { Install-WingetPackage 'Git.Git' }
        Refresh-ProcessPath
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
    if (-not (Test-CMake321)) { throw 'CMake 3.21 or newer is still unavailable after installation.' }
    if (-not (Test-Python311)) { throw 'Python 3.11 or newer is still unavailable after installation.' }
    if (-not (Get-VsCppInstallation)) { throw 'Visual Studio C++ Build Tools were not detected after installation.' }
    if ($IncludeSnes -and (-not (Test-GitBash) -or
        -not (Get-Command 'cargo.exe' -ErrorAction SilentlyContinue) -or
        -not (Get-Command 'rustc.exe' -ErrorAction SilentlyContinue))) {
        throw 'Git Bash and the Rust stable toolchain are required for SNES builds.'
    }
}

function Start-NativeBuildWorker {
    param([string]$LauncherPath, [string]$VsDevCmdPath)
    $workerArguments = @('--native-build-worker')
    if ($BuildAll) { $workerArguments += '--build-native-all' }
    else { $workerArguments += @('--build-native-game', $GameId) }
    if ($DecompileOnly) { $workerArguments += '--native-decompile-only' }
    $quoted = ($workerArguments | ForEach-Object { '"' + $_.Replace('"', '\"') + '"' }) -join ' '
    $commandLine = 'call "{0}" -no_logo -arch=amd64 -host_arch=amd64 && "{1}" {2}' -f $VsDevCmdPath, $LauncherPath, $quoted
    Write-Step 'Starting Retro Roulette with the Visual Studio compiler environment'
    Write-Host 'A launcher window will show live build progress. Keep it open until the builds finish.'
    & $env:ComSpec /d /s /c $commandLine
    return $LASTEXITCODE
}

$success = $false
$launcherReopened = $false
try {
    if (-not (Test-Path -LiteralPath $Launcher)) { throw "Retro Roulette launcher not found: $Launcher" }
    if ($BuildAll -eq (-not [string]::IsNullOrWhiteSpace($GameId))) {
        throw 'Internal request is invalid: specify either BuildAll or one GameId.'
    }
    Write-Host 'Retro Roulette will install any missing native-build tools and then build your game(s).' -ForegroundColor Green
    Write-Host 'Visual Studio C++ tools are a large one-time download. Windows may ask you to approve their installer.' -ForegroundColor Yellow
    Ensure-Prerequisites
    if ($WaitForProcessId -gt 0) {
        $originalLauncher = Get-Process -Id $WaitForProcessId -ErrorAction SilentlyContinue
        if ($originalLauncher) {
            Write-Step 'Waiting for the original launcher to close before reopening its library'
            Wait-Process -Id $WaitForProcessId
        }
    }
    $visualStudio = Get-VsCppInstallation
    if (-not $visualStudio) { throw 'Visual Studio Developer Command Prompt setup could not be located.' }
    $launcherPath = (Resolve-Path -LiteralPath $Launcher).Path
    $exitCode = Start-NativeBuildWorker -LauncherPath $launcherPath -VsDevCmdPath $visualStudio.DevCmd
    Start-Process -FilePath $launcherPath
    $launcherReopened = $true
    if ($exitCode -ne 0) { throw "Retro Roulette native build did not complete successfully (exit code $exitCode). The launcher has reopened; check its per-user log for details." }
    Write-Host "`nAll requested native builds completed successfully. Retro Roulette has reopened and is ready to use." -ForegroundColor Green
    $success = $true
}
catch {
    Write-Host "`nNative build setup failed: $($_.Exception.Message)" -ForegroundColor Red
    if (-not $launcherReopened -and (Test-Path -LiteralPath $Launcher)) {
        try {
            Start-Process -FilePath (Resolve-Path -LiteralPath $Launcher).Path
            Write-Host 'Retro Roulette has reopened.' -ForegroundColor Yellow
        } catch {
            Write-Host "Could not reopen Retro Roulette automatically: $($_.Exception.Message)" -ForegroundColor Yellow
        }
    }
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
if ($success) { [void](Read-Host 'Build complete. Press Enter to close this PowerShell window') }
else { [void](Read-Host 'Press Enter to close this PowerShell window') }
