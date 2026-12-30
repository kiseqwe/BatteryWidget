#Requires -Version 5.1
param(
    [string]$QtDir = $(if ($env:QT_ROOT_DIR) { $env:QT_ROOT_DIR } else { $env:Qt6_DIR }),
    [string]$BuildDir = "build-win",
    [string]$DistDir = "dist\BatteryWidget",
    [switch]$PackageZip,
    [switch]$BuildInstaller
)

$ErrorActionPreference = "Stop"

if (-not $QtDir) {
    $candidates = Get-ChildItem -Path "C:\Qt" -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^6\.' } |
        Sort-Object Name -Descending
    foreach ($c in $candidates) {
        $msvcPath = Join-Path $c.FullName "msvc2022_64"
        if (Test-Path $msvcPath) {
            $QtDir = $msvcPath
            break
        }
        $msvc2019 = Join-Path $c.FullName "msvc2019_64"
        if (Test-Path $msvc2019) {
            $QtDir = $msvc2019
            break
        }
    }
}

if (-not $QtDir -or -not (Test-Path $QtDir)) {
    throw "Qt6 не знайдено. Передайте шлях через -QtDir C:\Qt\6.8.x\msvc2022_64 або змінну Qt6_DIR."
}

$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..\..")
Push-Location $RepoRoot
try {
    $AbsDist = Join-Path $RepoRoot $DistDir
    Write-Host "==> Конфігурація CMake (Qt6: $QtDir)..." -ForegroundColor Cyan
    cmake -B $BuildDir -G Ninja `
        -DCMAKE_BUILD_TYPE=Release `
        -DCMAKE_PREFIX_PATH="$QtDir" `
        -DCMAKE_INSTALL_PREFIX="$AbsDist"

    Write-Host "==> Збірка Release..." -ForegroundColor Cyan
    cmake --build $BuildDir --parallel

    Write-Host "==> Встановлення та розгортання Qt DLL..." -ForegroundColor Cyan
    cmake --install $BuildDir

    $windeployqt = Join-Path $QtDir "bin\windeployqt.exe"
    & $windeployqt --release --no-translations --no-opengl-sw --dir "$AbsDist" (Join-Path $AbsDist "battery-widget.exe")

    if ($env:VCToolsRedistDir) {
        $crtDir = Get-ChildItem -Path (Join-Path $env:VCToolsRedistDir "x64") -Directory -Filter "Microsoft.VC*.CRT" -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($crtDir) {
            Copy-Item -Path (Join-Path $crtDir.FullName "*.dll") -Destination $AbsDist -Force
        }
    }

    if ($PackageZip) {
        $zipOut = Join-Path $RepoRoot "BatteryWidget-Windows-x64.zip"
        Write-Host "==> Створення $zipOut..." -ForegroundColor Cyan
        Compress-Archive -Path (Join-Path $AbsDist "*") -DestinationPath $zipOut -Force
    }

    if ($BuildInstaller) {
        $iscc = "C:\Program Files (x86)\Inno Setup 6\ISCC.exe"
        if (-not (Test-Path $iscc)) {
            throw "Inno Setup 6 не знайдено за шляхом $iscc"
        }
        Write-Host "==> Збірка інсталятора Inno Setup..." -ForegroundColor Cyan
        & $iscc "/DDistDir=$AbsDist" "/O$RepoRoot" "packaging\windows\installer.iss"
    }

    Write-Host "==> Готово! Збірка знаходиться у: $AbsDist" -ForegroundColor Green
} finally {
    Pop-Location
}
