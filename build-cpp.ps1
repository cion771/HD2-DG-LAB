$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    # Ensure WinLibs / winget links are in PATH for current session
    $wingetPkgs = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Packages'
    if (Test-Path $wingetPkgs) {
        $winlibs = Get-ChildItem $wingetPkgs -Directory -Filter 'BrechtSanders.WinLibs*' -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($winlibs) {
            $mingwBin = Join-Path $winlibs.FullName 'mingw64\bin'
            if (Test-Path $mingwBin) { $env:PATH = "$mingwBin;$env:PATH" }
        }
    }
    $wingetLinks = Join-Path $env:LOCALAPPDATA 'Microsoft\WinGet\Links'
    if (Test-Path $wingetLinks) {
        $env:PATH = "$wingetLinks;$env:PATH"
    }

    $buildDir = Join-Path $PSScriptRoot 'build/cpp-release'
    cmake -S cpp -B $buildDir -G Ninja -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE -ne 0) { throw 'CMake configure failed.' }

    cmake --build $buildDir --config Release -j
    if ($LASTEXITCODE -ne 0) { throw 'C++ build failed.' }

    $version = (Get-Content 'VERSION' -Raw).Trim()
    New-Item -ItemType Directory -Force -Path 'dist' | Out-Null
    $srcExe = Join-Path $buildDir 'HD2-DG-LAB-cpp.exe'
    $dstExe = "dist/HD2-DG-LAB-$version-cpp.exe"
    Copy-Item $srcExe $dstExe -Force
    Get-FileHash $dstExe -Algorithm SHA256
    $sizeMB = [math]::Round((Get-Item $dstExe).Length / 1MB, 2)
    Write-Host "Built standalone C++ exe: $dstExe ($sizeMB MB)"
} finally {
    Pop-Location
}
