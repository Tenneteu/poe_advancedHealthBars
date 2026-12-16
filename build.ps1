param([string]$Sdk)
$ErrorActionPreference='Stop'
$revision='f7c4e21a0ea602aba08c5a88e21d1115d59b911d'
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) {throw 'MSVC x64 is required'}
$dev=Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
$dir=New-Item -ItemType Directory -Path (Join-Path $env:TEMP ('DecayProbe-'+[guid]::NewGuid()))
if (!$Sdk) {
    Invoke-WebRequest "https://codeload.github.com/POEFixer/ExamplePlugin/zip/$revision" -OutFile "$dir\sdk.zip"
    if ((Get-FileHash "$dir\sdk.zip").Hash -ne 'D350F8155BE8E2BC4A00901D686BEE32A0FD15B9E6FFD273CF1AEAFBB7A81144') {throw 'SDK archive hash changed'}
    Expand-Archive "$dir\sdk.zip" "$dir\src"
    $Sdk="$dir\src\ExamplePlugin-$revision\POEFixer"
}
$Sdk=(Resolve-Path $Sdk).Path
Push-Location $dir
try {
    Copy-Item "$PSScriptRoot\*.cpp" .
    Copy-Item "$PSScriptRoot\Bars.h" .
    $flags="/nologo /std:c++20 /EHsc /O2 /MD /utf-8 /DNOMINMAX /DPLUGIN_EXPORTS /D_CRT_SECURE_NO_WARNINGS /DNDEBUG /I""$Sdk"""
    $imgui=(@('imgui','imgui_widgets','imgui_draw','imgui_tables') | ForEach-Object {"""$Sdk\imgui\$_.cpp"""}) -join ' '
    New-Item -ItemType Directory -Path 'Plugins\DecayProbe' | Out-Null
    & $env:ComSpec /d /c "call ""$dev"" -no_logo -arch=x64 -host_arch=x64 && cl $flags /MP /LD DecayProbe.cpp $imgui /link /Brepro && cl $flags Test.cpp imgui*.obj /link /Brepro && copy DecayProbe.dll Plugins\DecayProbe\ && Test.exe && dumpbin /exports DecayProbe.dll"
    if ($LASTEXITCODE) {throw 'Build or tests failed'}
    New-Item -ItemType Directory -Force "$PSScriptRoot\Plugins\DecayProbe" | Out-Null
    Copy-Item DecayProbe.dll "$PSScriptRoot\Plugins\DecayProbe" -Force
    Copy-Item Test.exe "$PSScriptRoot\ProbeTest.exe" -Force
} finally {Pop-Location}

