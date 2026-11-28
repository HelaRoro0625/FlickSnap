param(
    [switch]$SkipTests
)

$ErrorActionPreference = 'Stop'

$root = $PSScriptRoot
$src = Join-Path $root 'src'
$tests = Join-Path $root 'tests'
$build = Join-Path $root 'build'

$ucrtRoots = @()
if ($env:UCRT64_ROOT) {
    $ucrtRoots += $env:UCRT64_ROOT
}
$ucrtRoots += @(
    'C:\msys64\ucrt64',
    'D:\msys64\ucrt64',
    (Join-Path $env:USERPROFILE 'msys64\ucrt64')
)

$ucrtRoot = $null
foreach ($candidate in $ucrtRoots) {
    if ($candidate -and (Test-Path -LiteralPath (Join-Path $candidate 'bin\g++.exe'))) {
        $ucrtRoot = $candidate
        break
    }
}

if (-not $ucrtRoot) {
    throw 'UCRT64 toolchain not found. Install MSYS2 UCRT64 or set UCRT64_ROOT.'
}

$cxx = Join-Path $ucrtRoot 'bin\g++.exe'
$windres = Join-Path $ucrtRoot 'bin\windres.exe'
foreach ($tool in @($cxx, $windres)) {
    if (-not (Test-Path -LiteralPath $tool)) {
        throw "Missing tool: $tool"
    }
}

# cc1/cc1plus need the UCRT64 runtime DLLs that live next to the compiler.
$env:PATH = (Join-Path $ucrtRoot 'bin') + ';' + $env:PATH

New-Item -ItemType Directory -Force -Path $build | Out-Null

$commonFlags = @(
    '-std=c++17',
    '-O2',
    '-Wall',
    '-Wextra',
    '-Wpedantic',
    '-finput-charset=UTF-8',
    '-DUNICODE',
    '-D_UNICODE',
    '-D_WIN32_WINNT=0x0601',
    '-DWINVER=0x0601'
)

Write-Host "Using UCRT64: $ucrtRoot"

$resourceObject = Join-Path $build 'app.res.o'
Write-Host 'Compiling resources...'
& $windres '--codepage=65001' '-I' $src '-i' (Join-Path $src 'app.rc') '-O' 'coff' '-o' $resourceObject
if ($LASTEXITCODE -ne 0) {
    throw 'windres failed.'
}

$sources = @(
    'gesture.cpp',
    'settings.cpp',
    'logging.cpp',
    'theme.cpp',
    'about.cpp',
    'main.cpp'
)
$objects = @()
foreach ($source in $sources) {
    $object = Join-Path $build (([System.IO.Path]::GetFileNameWithoutExtension($source)) + '.o')
    Write-Host "Compiling $source..."
    & $cxx @commonFlags '-c' (Join-Path $src $source) '-o' $object
    if ($LASTEXITCODE -ne 0) {
        throw "Compilation failed: $source"
    }
    $objects += $object
}

$exe = Join-Path $build 'FlickSnap.exe'
Write-Host 'Linking...'
$linkFlags = @(
    '-municode',
    '-mwindows',
    '-static',
    '-static-libgcc',
    '-static-libstdc++',
    '-Wl,--nxcompat',
    '-Wl,--dynamicbase',
    '-o', $exe
)
$linkLibs = @(
    '-luser32',
    '-lshell32',
    '-lgdi32',
    '-ladvapi32',
    '-lcomctl32',
    '-lole32',
    '-luxtheme',
    '-ldwmapi',
    '-lgdiplus'
)
& $cxx @linkFlags @objects $resourceObject @linkLibs
if ($LASTEXITCODE -ne 0) {
    throw 'Link failed.'
}

if (-not $SkipTests) {
    Write-Host 'Building gesture tests...'
    $testExe = Join-Path $build 'gesture_tests.exe'
    & $cxx @commonFlags '-mconsole' '-I' $src (Join-Path $tests 'gesture_tests.cpp') (Join-Path $src 'gesture.cpp') '-o' $testExe
    if ($LASTEXITCODE -ne 0) {
        throw 'Test build failed.'
    }
    Write-Host 'Running gesture tests...'
    & $testExe
    if ($LASTEXITCODE -ne 0) {
        throw 'Gesture tests failed.'
    }
}

$info = Get-Item -LiteralPath $exe
Write-Host ''
Write-Host "Built: $exe"
Write-Host ("Size:  {0:N0} bytes" -f $info.Length)
