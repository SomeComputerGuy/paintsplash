param([Parameter(Mandatory)][string]$Folder)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
if (Test-Path $Folder) { throw "$Folder exists" }
New-Item -ItemType Directory "$Folder\magick" | Out-Null
function Get-Checked($url, $file, $sha256) {
    Invoke-WebRequest $url -OutFile $file -MaximumRetryCount 3 -RetryIntervalSec 5
    $found = (Get-FileHash $file -Algorithm SHA256).Hash
    if ($found -ne $sha256) { throw "$url is $found, expected $sha256" }
}
function Invoke-Checked($program) {
    $run = Start-Process $program -ArgumentList $args -Wait -PassThru -NoNewWindow
    if ($run.ExitCode) { throw "$program ended with $($run.ExitCode)" }
}
Get-Checked 'https://github.com/ip7z/7zip/releases/download/26.06/7z2606-arm64.exe' "$Folder\7z-setup.exe" '036a00d478ef81f4b4b85fb37b0f934d558341f3f51aa7d36d2a26454740e625'
Get-Checked 'https://github.com/ImageMagick/ImageMagick/releases/download/7.1.2-38/ImageMagick-7.1.2-38-portable-Q16-arm64.7z' "$Folder\magick.7z" 'd94ef96830ffc5e58305d1921df982a18e8c6253a463e001cefeacf5f1ce41a8'
Invoke-Checked "$Folder\7z-setup.exe" /S "/D=$Folder\7z"
Invoke-Checked "$Folder\7z\7z.exe" x "-o$Folder\magick" "$Folder\magick.7z"
Remove-Item "$Folder\7z-setup.exe", "$Folder\magick.7z"
