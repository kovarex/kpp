# SDL 3.4.18's C headers for the spec's interop snippets that import SDL3/SDL.h (compiler\tests\spec\run_spec.py),
# on a machine without the game's checkout: the release and SHA-256 that ci.yml's SDL steps pin.
# Downloads the pinned zip once, checks its SHA-256, unpacks its include\ into -Out, and prints the include directory
# (what KPP_SDL_INCLUDE names). gate.ps1 runs it.
#   powershell -ExecutionPolicy Bypass -File tools\sysroot\sdl.ps1 [-Out compiler\build\sysroots\sdl3]
param([string]$Out = "$PSScriptRoot\..\..\compiler\build\sysroots\sdl3")
$ErrorActionPreference = 'Stop'
$version = '3.4.18'
$url = "https://github.com/libsdl-org/SDL/releases/download/release-$version/SDL3-devel-$version-VC.zip"
$sha256 = '78D84602AE616CFE26B33A73B7D3B9B6B56E8A6650E53D92C9C6CA938F747ACD'
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$include = Join-Path $Out 'include'
$stamp = Join-Path $Out 'kpp-sysroot.txt'
if ((Test-Path $stamp) -and (Get-Content $stamp -Raw).Trim() -eq "SDL $version $sha256" -and (Test-Path "$include\SDL3\SDL.h")) { $include; exit 0 }
$zip = Join-Path $Out "SDL3-devel-$version-VC.zip"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
$ProgressPreference = 'SilentlyContinue' # (Invoke-WebRequest's progress bar makes it many times slower)
Invoke-WebRequest -Uri $url -OutFile $zip -UseBasicParsing
$got = (Get-FileHash $zip -Algorithm SHA256).Hash
if ($got -ne $sha256) { throw "$zip has SHA-256 $got, not the pinned $sha256" }
$unpacked = Join-Path $Out 'unpacked'
foreach ($old in $unpacked, $include) { if (Test-Path $old) { & cmd /c rd /s /q $old } }
Expand-Archive -Path $zip -DestinationPath $unpacked -Force
Move-Item "$unpacked\SDL3-$version\include" $include
& cmd /c rd /s /q $unpacked
Remove-Item $zip
if (-not (Test-Path "$include\SDL3\SDL.h")) { throw "$url held no include\SDL3\SDL.h" }
[IO.File]::WriteAllText($stamp, "SDL $version $sha256`n")
$include
