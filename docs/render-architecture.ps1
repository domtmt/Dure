# docs/architecture.svg를 docs/architecture.png로 변환한다 (Edge 필요).
# 사용: powershell -ExecutionPolicy Bypass -File docs\render-architecture.ps1
$docs = Split-Path -Parent $MyInvocation.MyCommand.Path
$edge = "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe"
if (-not (Test-Path $edge)) { $edge = "$env:ProgramFiles\Microsoft\Edge\Application\msedge.exe" }
if (-not (Test-Path $edge)) { throw "msedge.exe not found" }

# 그림 크기는 SVG의 width, height에서 읽는다.
[xml]$svg = Get-Content (Join-Path $docs 'architecture.svg') -Encoding UTF8
$w = [int]$svg.svg.width
$h = [int]$svg.svg.height

$profile = Join-Path $env:TEMP ("dure_edge_" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $profile | Out-Null
$url = 'file:///' + ((Join-Path $docs 'architecture.svg') -replace '\\', '/')
$out = Join-Path $docs 'architecture.png'
Start-Process $edge -Wait -ArgumentList @(
    '--headless=new', '--disable-gpu', '--hide-scrollbars', "--user-data-dir=$profile",
    "--window-size=$w,$h", '--force-device-scale-factor=1.5', "--screenshot=$out", $url)
Remove-Item -Recurse -Force $profile -ErrorAction SilentlyContinue
Write-Host "wrote $out ($w x $h)"
