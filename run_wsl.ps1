# Build & launch OSProjectMotherboard inside WSL2 with a WSLg 3D window
#   .\run_wsl.ps1 [-Rebuild] [-Mock] [-Distro Ubuntu] [app options such as --mock=amd]
param(
    [switch]$Mock,
    [switch]$Rebuild,
    [string]$Distro = "", # Empty = WSL's default distribution
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$AppArgs
)

$wslArgs = @("--cd", $PSScriptRoot) # The project is wherever this script is
if ($Distro) { $wslArgs = @("-d", $Distro) + $wslArgs }
$flags = @($AppArgs | Where-Object { $_ })
if ($Mock) { $flags += "--mock" }

& wsl @wslArgs -- env "MB_REBUILD=$([int][bool]$Rebuild)" bash ./run_wsl.sh @flags
exit $LASTEXITCODE
