$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$VsWhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
if (!(Test-Path $VsWhere)) { throw "Visual Studio Installer / vswhere.exe was not found." }

$Vs = & $VsWhere -latest -products "*" -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$Vs -or $LASTEXITCODE -ne 0) { throw "Visual Studio C++ x64 build tools are missing." }
$VcVars = Join-Path $Vs "VC\Auxiliary\Build\vcvars64.bat"
if (!(Test-Path $VcVars)) { throw "vcvars64.bat was not found: $VcVars" }

$Sources = @(
    "src\main.cpp",
    "src\frontend\lexer.cpp",
    "src\frontend\parser.cpp",
    "src\frontend\loader.cpp",
    "src\semantic\analyzer.cpp",
    "src\semantic\analyzer_calls.cpp",
    "src\semantic\library.cpp",
    "src\semantic\constants.cpp",
    "src\semantic\globals.cpp",
    "src\semantic\effects.cpp",
    "src\semantic\linux_memory.cpp",
    "src\semantic\type_rules.cpp",
    "src\semantic\maps.cpp",
    "src\semantic\free.cpp",
    "src\semantic\liveness.cpp",
    "src\semantic\release.cpp",
    "src\semantic\release_plan.cpp",
    "src\semantic\release_temporaries.cpp",
    "src\semantic\together_plan.cpp",
    "src\semantic\together_maps.cpp",
    "src\semantic\together_lower.cpp",
    "src\semantic\attempt.cpp",
    "src\optimizer\optimizer.cpp",
    "src\backend\masm_emitter.cpp",
    "src\backend\masm_workers.cpp",
    "src\backend\masm_commands.cpp",
    "src\backend\llvm_emitter.cpp",
    "src\backend\llvm_commands.cpp",
    "src\backend\llvm_workers.cpp",
    "src\backend\llvm_attempt.cpp",
    "src\backend\llvm_draw.cpp",
    "src\backend\native.cpp",
    "src\backend\native_parse.cpp",
    "src\backend\native_optimize.cpp",
    "src\backend\native_loops.cpp",
    "src\backend\native_inline.cpp",
    "src\backend\native_codegen.cpp",
    "src\backend\native_x64.cpp",
    "src\backend\native_elf.cpp",
    "src\backend\native_pe.cpp"
)
$SourceArgs = ($Sources | ForEach-Object { '"' + (Join-Path $Root $_) + '"' }) -join " "
$Output = Join-Path $Root "kith.exe"
$BuildCommand = 'call "' + $VcVars + '" >nul && cl /nologo /std:c++20 /O2 /EHsc /W4 /permissive- /D_CRT_SECURE_NO_WARNINGS /D_SILENCE_CXX20_U8PATH_DEPRECATION_WARNING /Fe:"' + $Output + '" ' + $SourceArgs
Push-Location $Root
try {
    & cmd.exe /d /s /c $BuildCommand
    if ($LASTEXITCODE -ne 0) { throw "Kith compiler bootstrap failed with exit code $LASTEXITCODE." }
} finally {
    Pop-Location
}
Write-Host "Built $Output" -ForegroundColor Green

$Clang = Join-Path $Vs "VC\Tools\Llvm\x64\bin\clang.exe"
if (!(Test-Path $Clang)) { $Clang = Join-Path $Vs "VC\Tools\Llvm\bin\clang.exe" }
if (!(Test-Path $Clang)) { $Clang = "C:\Program Files\LLVM\bin\clang.exe" }
if (!(Test-Path $Clang)) {
    $Found = Get-Command clang.exe -ErrorAction SilentlyContinue
    if ($Found) { $Clang = $Found.Source }
}
$RuntimeObject = Join-Path $Root "kith-runtime-windows.obj"
if (Test-Path $Clang) {
    $RuntimeIr = Join-Path ([System.IO.Path]::GetTempPath()) "kith-runtime.ll"
    & $Output --emit-runtime $RuntimeIr
    if ($LASTEXITCODE -eq 0) {
        & $Clang '-target' 'x86_64-pc-windows-msvc' '-Wno-override-module' '-mno-stack-arg-probe' '-msse4.1' `
            '-ffunction-sections' '-fdata-sections' '-x' 'ir' '-O2' '-c' $RuntimeIr '-o' $RuntimeObject
        if ($LASTEXITCODE -ne 0) { Remove-Item $RuntimeObject -ErrorAction SilentlyContinue }
    }
    $global:LASTEXITCODE = 0
    Remove-Item $RuntimeIr -ErrorAction SilentlyContinue
}
if (Test-Path $RuntimeObject) {
    Write-Host "Built $RuntimeObject" -ForegroundColor Green
} else {
    Write-Host "The Kith runtime could not be built (clang is missing or failed), so programs are built with the MASM backend." -ForegroundColor Yellow
}

$EnvironmentKey = Get-Item "HKCU:\Environment"
$UserPath = $EnvironmentKey.GetValue("Path", "", "DoNotExpandEnvironmentNames")
$Entries = @($UserPath -split ";" | Where-Object { $_ -ne "" })
if ($Entries -notcontains $Root) {
    Set-ItemProperty -Path "HKCU:\Environment" -Name "Path" -Value ((@($Entries) + $Root) -join ";") -Type ExpandString
    [Environment]::SetEnvironmentVariable("KITH_HOME", $Root, "User")
    Write-Host "Added $Root to your PATH. Open a new terminal, then type kith in any folder." -ForegroundColor Cyan
} else {
    Write-Host "kith is on your PATH: type kith in any folder." -ForegroundColor Cyan
}
if (($env:Path -split ";") -notcontains $Root) { $env:Path = "$env:Path;$Root" }
