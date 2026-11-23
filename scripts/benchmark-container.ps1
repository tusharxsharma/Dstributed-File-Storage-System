param(
    [ValidateRange(1, 1024)] [int] $SizeMiB = 64,
    [ValidateRange(1, 20)] [int] $Runs = 3
)

$ErrorActionPreference = 'Stop'
$dockerCommand = Get-Command docker -ErrorAction SilentlyContinue
$dockerCandidates = @()
if ($dockerCommand) { $dockerCandidates += $dockerCommand.Source }
if ($env:LOCALAPPDATA) {
    $dockerCandidates += Join-Path $env:LOCALAPPDATA 'Programs/DockerDesktop/resources/bin/docker.exe'
}
if ($env:USERPROFILE) {
    $dockerCandidates += Join-Path $env:USERPROFILE 'AppData/Local/Programs/DockerDesktop/resources/bin/docker.exe'
}
$dockerExe = $dockerCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $dockerExe) { throw 'Docker CLI was not found. Install Docker Desktop and start its Linux engine.' }
$dockerDirectory = Split-Path -Parent $dockerExe
$env:PATH = "$dockerDirectory;$env:PATH"

& $dockerExe build --file Dockerfile.benchmark --tag dfs-benchmark:local .
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $dockerExe run --rm dfs-benchmark:local $SizeMiB $Runs
exit $LASTEXITCODE
