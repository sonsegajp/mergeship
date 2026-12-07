# MergeShip2 for Android: builds the native libraries and the APK.
#
#   powershell -File android\build_android.ps1             # build what changed, package the APK
#   powershell -File android\build_android.ps1 -Install    # ... and install it on the phone (adb)
#   powershell -File android\build_android.ps1 -Configure  # re-run CMake for the three trees first
#   powershell -File android\build_android.ps1 -Abi armeabi-v7a -Device 192.168.0.16:5555 -Install
#                                                          # 32-bit devices (Google TVs such as TCL's QM6K)
#
# Trees (build\android, <tag> = arm64 or arm32): deps-<tag> (android\deps: SDL2, SDL2_net, Ogg, Vorbis, Opus,
# OpusFile, libzip, libpng, json, tinyxml2, spdlog, installed into prefix-<tag>), lus-<tag> (host\: libultraship.so +
# libmain.so), soh-<tag> (Shipwright, libsoh.so) and 2ship-<tag> (2ship2harkinian, lib2ship.so), all
# -DMERGESHIP_HOSTED=ON and USE_OPENGLES. The APK (android\app) packages one ABI's libraries with libc++_shared.so and
# SDL's Java activity; it is signed with the SDK's debug key (a personal build).
#
# The device needs the archives in the app's folder, Android/data/com.mergeship2.app/files: soh.o2r, mergeship2.o2r
# and 2ship.o2r (from build\latest), and oot.o2r and mm.o2r (made from your ROMs by the Windows build).
# -PushArchives copies them there with adb.
param(
    [switch]$Configure,
    [switch]$Install,
    [switch]$PushArchives,
    [string]$ArchiveDir = '',
    [ValidateSet('arm64-v8a', 'armeabi-v7a')][string]$Abi = 'arm64-v8a',
    [string]$Device = '',
    [switch]$KeepGoing,
    [int]$Jobs = 6
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$out = Join-Path $root 'build\android'
$abi = $Abi
$tag = if ($abi -eq 'armeabi-v7a') { 'arm32' } else { 'arm64' }
$triple = if ($abi -eq 'armeabi-v7a') { 'arm-linux-androideabi' } else { 'aarch64-linux-android' }
$sdk = 'C:\Android\sdk'
$ndk = Join-Path $sdk 'ndk\28.2.13676358'
$ninja = Join-Path $sdk 'cmake\3.22.1\bin\ninja.exe'
$adb = Join-Path $sdk 'platform-tools\adb.exe'
$gradle = 'C:\Android\gradle-8.7\bin\gradle.bat'
$cmake = 'C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
$prefix = Join-Path $out "prefix-$tag"
$adbArgs = if ($Device) { @('-s', $Device) } else { @() }
$toolchain = Join-Path $ndk 'build\cmake\android.toolchain.cmake'
if (-not $env:JAVA_HOME) { $env:JAVA_HOME = 'C:\Program Files\Eclipse Adoptium\jdk-17.0.18.8-hotspot' }
# libultraship's FetchContent patches fail under Git for Windows' default core.autocrlf=true.
$env:GIT_CONFIG_COUNT = '1'; $env:GIT_CONFIG_KEY_0 = 'core.autocrlf'; $env:GIT_CONFIG_VALUE_0 = 'false'

function Invoke-Checked([string]$what, [scriptblock]$block) {
    & $block
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit $LASTEXITCODE)" }
}

$common = @('-G', 'Ninja', "-DCMAKE_MAKE_PROGRAM=$ninja", "-DCMAKE_TOOLCHAIN_FILE=$toolchain",
            "-DANDROID_ABI=$abi", '-DANDROID_PLATFORM=android-26', '-DANDROID_STL=c++_shared',
            '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_PREFIX_PATH=$prefix", "-DCMAKE_FIND_ROOT_PATH=$prefix")

# 1. The dependencies (once).
if (-not (Test-Path (Join-Path $prefix 'lib\libSDL2.so'))) {
    $deps = Join-Path $out "deps-$tag"
    Invoke-Checked 'configure deps' { & $cmake -S (Join-Path $root 'android\deps') -B $deps @common "-DMS_PREFIX=$prefix" }
    Invoke-Checked 'build deps' { & $cmake --build $deps -j 4 }
}

# 2. The three native trees.
$gameOptions = @('-DMERGESHIP_HOSTED=ON', '-DUSE_OPENGLES=ON', "-DOPUSFILE_INCLUDE_DIR=$prefix/include/opus")
$trees = @(
    @{ Name = 'lus'; Source = 'host'; Binary = "lus-$tag"; Target = 'main'; Extra = @() },
    @{ Name = 'soh'; Source = 'Shipwright'; Binary = "soh-$tag"; Target = 'soh'; Extra = $gameOptions },
    @{ Name = '2ship'; Source = '2ship2harkinian'; Binary = "2ship-$tag"; Target = '2ship'; Extra = $gameOptions }
)
$failedTrees = @()
foreach ($tree in $trees) {
    $bin = Join-Path $out $tree.Binary
    if ($Configure -or -not (Test-Path (Join-Path $bin 'build.ninja'))) {
        Invoke-Checked "configure $($tree.Name)" { & $cmake -S (Join-Path $root $tree.Source) -B $bin @common @($tree.Extra) }
    }
    if ($KeepGoing) {
        # every tree, every file that compiles: one run lists all the errors
        & $cmake --build $bin --target $tree.Target -j $Jobs -- -k 0
        if ($LASTEXITCODE -ne 0) { $failedTrees += $tree.Name }
    } else {
        Invoke-Checked "build $($tree.Name)" { & $cmake --build $bin --target $tree.Target -j $Jobs }
    }
}
if ($failedTrees.Count -gt 0) { throw "build failed: $($failedTrees -join ', ')" }

# 3. The APK's native libraries and SDL's Java sources.
$jni = Join-Path $out "jniLibs\$abi"
New-Item -ItemType Directory -Force $jni | Out-Null
$libs = @(
    (Join-Path $prefix 'lib\libSDL2.so'),
    (Join-Path $prefix 'lib\libSDL2_net.so'),
    (Join-Path $ndk "toolchains\llvm\prebuilt\windows-x86_64\sysroot\usr\lib\$triple\libc++_shared.so"),
    (Join-Path $out "lus-$tag\libultraship\src\libultraship.so"),
    (Join-Path $out "lus-$tag\libmain.so"),
    (Get-ChildItem (Join-Path $out "soh-$tag") -Recurse -Filter 'libsoh.so' | Select-Object -First 1).FullName,
    (Get-ChildItem (Join-Path $out "2ship-$tag") -Recurse -Filter 'lib2ship.so' | Select-Object -First 1).FullName
)
foreach ($lib in $libs) {
    if (-not $lib -or -not (Test-Path $lib)) { throw "missing native library: $lib" }
    Copy-Item $lib $jni -Force
}
$sdlJava = Join-Path $out 'sdl-java\org\libsdl\app'
New-Item -ItemType Directory -Force $sdlJava | Out-Null
Copy-Item (Join-Path $out "deps-$tag\sdl2-prefix\src\sdl2\android-project\app\src\main\java\org\libsdl\app\*.java") $sdlJava -Force

# 4. The APK (only this ABI's libraries: msAbi sets the APK's abiFilters).
$localProperties = Join-Path $root 'android\local.properties'
if (-not (Test-Path $localProperties)) { Set-Content $localProperties "sdk.dir=$($sdk -replace '\\','/')" -Encoding ascii }
Invoke-Checked 'gradle' { & $gradle -p (Join-Path $root 'android') --no-daemon "-PmsAbi=$abi" assembleRelease }
$apk = Join-Path $root 'android\app\build\outputs\apk\release\app-release.apk'
Write-Host "APK: $apk"

if ($Install) {
    Invoke-Checked 'adb install' { & $adb @adbArgs install -r $apk }
}
if ($PushArchives) {
    $from = if ($ArchiveDir) { $ArchiveDir } else { Join-Path $root 'build\latest' }
    $dest = '/sdcard/Android/data/com.mergeship2.app/files/'
    & $adb @adbArgs shell mkdir -p $dest | Out-Null
    foreach ($name in @('soh.o2r', 'mergeship2.o2r', '2ship.o2r', 'oot.o2r', 'mm.o2r')) {
        $file = Join-Path $from $name
        if (Test-Path $file) { Invoke-Checked "adb push $name" { & $adb @adbArgs push $file $dest } } else { Write-Host "not found: $file" }
    }
}
