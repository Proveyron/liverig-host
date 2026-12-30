# Builds the VST3 plugins in plugins/ for Android (arm64) and puts them where LiveRig's APK build
# picks them up: <Android>/plugins-android/arm64-v8a/libvst3_<Name_With_Underscores>.so.
# LiveRig turns each into a "<Name>.vst3" bundle on the phone (Engine::installBundledPlugins).
#
# Any open-source VST3 can join: build it against the VST3 SDK for arm64-v8a Android (no JUCE
# inside the plugin) and drop the .so in the same folder with that name.
#
# usage: powershell -File build_android_plugins.ps1 -Repo <repo> -Sdk <vst3sdk> -Android <android folder> [-Build <temp folder>]
param([Parameter(Mandatory)] [string] $Repo, [Parameter(Mandatory)] [string] $Sdk,
      [Parameter(Mandatory)] [string] $Android, [string] $Build = (Join-Path $env:TEMP "lr-android-plugins"))

$ErrorActionPreference = "Stop"
$ndk = Get-ChildItem (Join-Path $env:ANDROID_HOME "ndk") -Directory | Sort-Object Name -Descending | Select-Object -First 1
$cmake = Get-ChildItem (Join-Path $env:ANDROID_HOME "cmake") -Directory | Sort-Object Name -Descending | Select-Object -First 1
$env:PATH = (Join-Path $cmake.FullName "bin") + ";" + $env:PATH
$out = Join-Path $Android "plugins-android\arm64-v8a"
New-Item -ItemType Directory -Force $out | Out-Null

foreach ($plugin in Get-ChildItem (Join-Path $Repo "plugins") -Directory) {
    if ($plugin.Name -in @("common", "test") -or -not (Test-Path (Join-Path $plugin.FullName "CMakeLists.txt"))) { continue }
    $b = Join-Path $Build $plugin.Name
    $ErrorActionPreference = "Continue"
    cmake -S $plugin.FullName -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release "-DVST3_SDK=$Sdk" `
        "-DCMAKE_TOOLCHAIN_FILE=$($ndk.FullName)\build\cmake\android.toolchain.cmake" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=26 | Out-Null
    cmake --build $b 2>&1 | Select-String -Pattern " error|FAILED" | ForEach-Object { Write-Host $_.Line }
    $ErrorActionPreference = "Stop"
    foreach ($so in Get-ChildItem $b -Recurse -Filter *.so | Where-Object { $_.Directory.Name -eq "aarch64-linux" }) {
        $name = "libvst3_" + ($so.BaseName -replace " ", "_") + ".so"
        Copy-Item $so.FullName (Join-Path $out $name) -Force
        "{0} -> {1} ({2:N0} bytes)" -f $so.Name, $name, $so.Length
    }
}
