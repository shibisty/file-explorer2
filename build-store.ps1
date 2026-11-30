<#
.SYNOPSIS
  Builds Explorer 2 as an MSIX package for the Microsoft Store.

.DESCRIPTION
  1. Release build with Qt (MinGW + Ninja from the Qt Online Installer).
  2. Package layout: explorer2.exe, Qt (windeployqt), MinGW runtime, WebView2Loader.dll,
     libssh2 + OpenSSL, tile and icon assets.
  3. AppxManifest.xml from packaging\msix\AppxManifest.xml.in + store.config.json.
  4. resources.pri (MakePri) so Windows picks the right icon sizes.
  5. MakeAppx: <out>\Explorer2_<version>_x64.msix and .msixupload for Partner Center.
  Optional: -Sign signs the package with a local test certificate (created on first use)
  so it can be installed on this PC; -Install installs it; -Wack runs the
  Windows App Certification Kit.

.EXAMPLE
  .\build-store.ps1                              # package for upload to the Store
  .\build-store.ps1 -Version 2.1.0.0             # with a new version
  .\build-store.ps1 -Sign -Install               # test install on this PC
  .\build-store.ps1 -NoBuild -Sign -Install      # repackage the existing build
#>
param(
    [string]$Version = "",
    [string]$QtDir = "C:\Qt\6.11.1\mingw_64",
    [string]$QtTools = "C:\Qt\Tools",
    [string]$OutDir = "dist-store",
    [string]$Arch = "x64",
    [switch]$NoBuild,
    [switch]$Sign,
    [switch]$Install,
    [switch]$Wack
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
Set-Location $root

function Step($text) { Write-Host "`n==> $text" -ForegroundColor Cyan }
function Fail($text) { Write-Host "ERROR: $text" -ForegroundColor Red; exit 1 }

# ---------------------------------------------------------------- settings
$cfgPath = Join-Path $root "packaging\msix\store.config.json"
if (-not (Test-Path $cfgPath)) { Fail "No $cfgPath" }
$cfg = Get-Content $cfgPath -Raw -Encoding UTF8 | ConvertFrom-Json
if ($Version -eq "") { $Version = $cfg.version }
if ($Version -notmatch '^\d+\.\d+\.\d+\.\d+$') { Fail "Version must look like 2.1.0.0, not '$Version'" }
$parts = $Version.Split('.')
if ($parts[3] -ne "0") { Write-Warning "The Store requires the last part of the version to be 0 ($Version)" }
$cmakeVersion = "$($parts[0]).$($parts[1]).$($parts[2])"
if ($cfg.publisher -like "*00000000-0000*") {
    Write-Warning "store.config.json still has the sample publisher. Fill identityName/publisher/publisherDisplayName from Partner Center before uploading."
}

# ---------------------------------------------------------------- tools
function Find-Tool($name, [string[]]$dirs) {
    foreach ($d in $dirs) {
        if ($d -and (Test-Path (Join-Path $d $name))) { return (Join-Path $d $name) }
    }
    $cmd = Get-Command $name -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return $null
}

$sdkBin = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory -ErrorAction SilentlyContinue |
    Where-Object { $_.Name -match '^10\.' -and (Test-Path (Join-Path $_.FullName "x64\makeappx.exe")) } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $sdkBin) { Fail "Windows 10/11 SDK not found (makeappx.exe). Install it with Visual Studio Installer or from https://developer.microsoft.com/windows/downloads/windows-sdk/" }
$sdk = Join-Path $sdkBin.FullName "x64"
$makeappx = Join-Path $sdk "makeappx.exe"
$makepri = Join-Path $sdk "makepri.exe"
$signtool = Join-Path $sdk "signtool.exe"

$mingwDir = Get-ChildItem $QtTools -Directory -Filter "mingw*_64" -ErrorAction SilentlyContinue | Sort-Object Name -Descending | Select-Object -First 1
$pathAdd = @("$QtDir\bin")
if ($mingwDir) { $pathAdd += (Join-Path $mingwDir.FullName "bin") }
$pathAdd += @("$QtTools\CMake_64\bin", "$QtTools\Ninja")
$env:PATH = ($pathAdd -join ";") + ";" + $env:PATH

$cmake = Find-Tool "cmake.exe" @("$QtTools\CMake_64\bin")
$windeployqt = Find-Tool "windeployqt.exe" @("$QtDir\bin")
if (-not $windeployqt) { $windeployqt = Find-Tool "windeployqt6.exe" @("$QtDir\bin") }
if (-not $NoBuild -and -not $cmake) { Fail "cmake.exe not found (Qt Tools\CMake_64 or PATH)" }
if (-not $windeployqt) { Fail "windeployqt.exe not found in $QtDir\bin" }

# ---------------------------------------------------------------- build
$build = Join-Path $root "build-store"
if (-not $NoBuild) {
    Step "Release build $cmakeVersion ($QtDir)"
    & $cmake -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$QtDir" "-DEXPLORER2_VERSION=$cmakeVersion"
    if ($LASTEXITCODE -ne 0) { Fail "cmake configure failed" }
    & $cmake --build $build --config Release
    if ($LASTEXITCODE -ne 0) { Fail "build failed" }
}
$exe = Join-Path $build "explorer2.exe"
if (-not (Test-Path $exe)) { Fail "No $exe (run without -NoBuild)" }

# ---------------------------------------------------------------- package layout
Step "Package layout"
$out = Join-Path $root $OutDir
$layout = Join-Path $out "layout"
if (Test-Path $layout) { Remove-Item $layout -Recurse -Force }
New-Item -ItemType Directory -Force -Path $layout | Out-Null
Copy-Item $exe $layout
foreach ($dll in @("WebView2Loader.dll", "libssh2*.dll", "libcrypto-3-x64.dll", "libssl-3-x64.dll", "zlib1.dll")) {
    Get-ChildItem $build -Filter $dll -ErrorAction SilentlyContinue | ForEach-Object { Copy-Item $_.FullName $layout }
}
if (-not (Test-Path (Join-Path $layout "WebView2Loader.dll"))) { Write-Warning "WebView2Loader.dll is missing: the built-in browser will not work" }
if ((Test-Path (Join-Path $layout "libssh2.dll")) -and -not (Test-Path (Join-Path $layout "libcrypto-3-x64.dll"))) {
    Fail "libssh2.dll needs libcrypto-3-x64.dll, which was not found next to the build (see CMake warning)"
}

& $windeployqt --release --compiler-runtime --no-system-d3d-compiler --no-opengl-sw --no-translations (Join-Path $layout "explorer2.exe")
if ($LASTEXITCODE -ne 0) { Fail "windeployqt failed" }
# MinGW runtime, if windeployqt did not copy it
if ($mingwDir) {
    foreach ($rt in @("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll")) {
        $src = Join-Path $mingwDir.FullName "bin\$rt"
        if ((Test-Path $src) -and -not (Test-Path (Join-Path $layout $rt))) { Copy-Item $src $layout }
    }
}
Get-ChildItem $layout -Recurse -Include *.pdb, *.debug | Remove-Item -Force -ErrorAction SilentlyContinue

# Assets
Copy-Item (Join-Path $root "packaging\msix\Assets") (Join-Path $layout "Assets") -Recurse

# ---------------------------------------------------------------- manifest
Step "AppxManifest.xml ($Version, $Arch)"
function Esc([string]$s) { return [System.Security.SecurityElement]::Escape($s) }
$resources = ($cfg.languages | ForEach-Object { "    <Resource Language=`"$_`" />" }) -join "`r`n"
$extraCaps = ""
if ($cfg.allowElevation) { $extraCaps = "    <rescap:Capability Name=`"allowElevation`" />" }
$manifest = Get-Content (Join-Path $root "packaging\msix\AppxManifest.xml.in") -Raw -Encoding UTF8
$tokens = [ordered]@{
    "@IDENTITY_NAME@"          = (Esc $cfg.identityName)
    "@PUBLISHER_DISPLAY_NAME@" = (Esc $cfg.publisherDisplayName)
    "@PUBLISHER@"              = (Esc $cfg.publisher)
    "@DISPLAY_NAME@"           = (Esc $cfg.displayName)
    "@SHORT_NAME@"             = (Esc $cfg.shortName)
    "@DESCRIPTION@"            = (Esc $cfg.description)
    "@VERSION@"                = $Version
    "@ARCH@"                   = $Arch
    "@MIN_VERSION@"            = $cfg.minWindowsVersion
    "@MAX_VERSION_TESTED@"     = $cfg.maxVersionTested
    "@RESOURCES@"              = $resources
    "@EXTRA_CAPABILITIES@"     = $extraCaps
}
foreach ($t in $tokens.GetEnumerator()) { $manifest = $manifest.Replace($t.Key, [string]$t.Value) }
if ($manifest -match "@[A-Z_]+@") { Fail "Unfilled token in the manifest: $($Matches[0])" }
[System.IO.File]::WriteAllText((Join-Path $layout "AppxManifest.xml"), $manifest, (New-Object System.Text.UTF8Encoding($false)))

# ---------------------------------------------------------------- resources.pri
Step "resources.pri"
$priCfg = Join-Path $out "priconfig.xml"
& $makepri createconfig /cf $priCfg /dq ($cfg.languages[0]) /pv 10.0.0 /o | Out-Null
if ($LASTEXITCODE -ne 0) { Fail "makepri createconfig failed" }
& $makepri new /pr $layout /cf $priCfg /mn (Join-Path $layout "AppxManifest.xml") /of (Join-Path $layout "resources.pri") /o | Out-Null
if ($LASTEXITCODE -ne 0) { Fail "makepri new failed" }

# ---------------------------------------------------------------- MSIX
Step "MSIX"
$name = "Explorer2_$($Version)_$Arch"
$msix = Join-Path $out "$name.msix"
& $makeappx pack /d $layout /p $msix /o
if ($LASTEXITCODE -ne 0) { Fail "makeappx pack failed" }

# .msixupload — what Partner Center expects (a zip with the package)
$upload = Join-Path $out "$name.msixupload"
$zip = Join-Path $out "$name.zip"
if (Test-Path $zip) { Remove-Item $zip -Force }
Compress-Archive -Path $msix -DestinationPath $zip -Force
Move-Item $zip $upload -Force

# ---------------------------------------------------------------- local test signing
if ($Sign -or $Install) {
    Step "Signing with a test certificate ($($cfg.publisher))"
    $cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $cfg.publisher -and $_.HasPrivateKey -and $_.NotAfter -gt (Get-Date) } | Select-Object -First 1
    if (-not $cert) {
        $cert = New-SelfSignedCertificate -Type Custom -Subject $cfg.publisher -KeyUsage DigitalSignature `
            -FriendlyName "Explorer 2 test signing" -CertStoreLocation "Cert:\CurrentUser\My" `
            -TextExtension @("2.5.29.37={text}1.3.6.1.5.5.7.3.3", "2.5.29.19={text}")
        Write-Host "Created certificate $($cert.Thumbprint)"
    }
    # The package installs only if Windows trusts the certificate: Local Machine > Trusted People (needs admin)
    $trusted = Get-ChildItem Cert:\LocalMachine\TrustedPeople -ErrorAction SilentlyContinue | Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
    if (-not $trusted) {
        $cer = Join-Path $out "Explorer2-test.cer"
        Export-Certificate -Cert $cert -FilePath $cer | Out-Null
        Write-Host "Trusting the test certificate (administrator prompt)..."
        Start-Process powershell -Verb RunAs -Wait -ArgumentList "-NoProfile -Command Import-Certificate -FilePath '$cer' -CertStoreLocation Cert:\LocalMachine\TrustedPeople"
    }
    & $signtool sign /fd SHA256 /sha1 $cert.Thumbprint $msix
    if ($LASTEXITCODE -ne 0) { Fail "signtool failed" }
}

if ($Install) {
    Step "Installing"
    Add-AppxPackage -Path $msix -ForceUpdateFromAnyVersion -ForceApplicationShutdown
    Write-Host "Installed. Start: Start menu > $($cfg.displayName), or 'explorer2' in a terminal."
}

if ($Wack) {
    Step "Windows App Certification Kit"
    $appcert = "${env:ProgramFiles(x86)}\Windows Kits\10\App Certification Kit\appcert.exe"
    if (-not (Test-Path $appcert)) { Fail "appcert.exe not found (Windows SDK > App Certification Kit)" }
    $report = Join-Path $out "wack-report.xml"
    Start-Process $appcert -Verb RunAs -Wait -ArgumentList "test -appxpackagepath `"$msix`" -reportoutputpath `"$report`""
    Write-Host "Report: $report"
}

Step "Done"
Write-Host "Package:           $msix"
Write-Host "For Partner Center: $upload"
