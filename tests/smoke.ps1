param(
    [ValidateSet("masm", "llvm")][string]$Backend = "masm",
    [ValidateSet("O2", "O3")][string]$OptLevel = "O2"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Compiler = Join-Path $Root "kith.exe"
$BuildScript = Join-Path $Root "scripts\build.ps1"
$BuildDirectory = Join-Path $Root "build"
Set-Location $Root

if (!(Test-Path $Compiler)) { & $BuildScript }
if (!(Test-Path $Compiler)) { throw "Compiler binary was not produced: $Compiler" }
New-Item -ItemType Directory -Force -Path $BuildDirectory | Out-Null

$Failures = 0

function Invoke-KithCase {
    param(
        [Parameter(Mandatory=$true)][string]$Case,
        [string[]]$Expected = @()
    )

    $Source = Join-Path $Root ("tests\cases\" + $Case + ".kth")
    $Output = Join-Path $BuildDirectory ("case-" + $Case + ".exe")
    $BuildLog = & $Compiler --build $Source -out $Output --force --backend $Backend --opt-level $OptLevel 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        Write-Host ("[FAIL] " + $Case + " (compile)") -ForegroundColor Red
        Write-Host $BuildLog
        $script:Failures++
        return
    }

    $RunLog = & $Output 2>&1 | Out-String
    if ($LASTEXITCODE -ne 0) {
        Write-Host ("[FAIL] " + $Case + " (run)") -ForegroundColor Red
        Write-Host $RunLog
        $script:Failures++
        return
    }

    foreach ($Needle in $Expected) {
        if (!$RunLog.Contains($Needle)) {
            Write-Host ("[FAIL] " + $Case + " (missing '" + $Needle + "')") -ForegroundColor Red
            Write-Host $RunLog
            $script:Failures++
            return
        }
    }
    Write-Host ("[PASS] " + $Case) -ForegroundColor Green
}

Invoke-KithCase "basics"   -Expected @("sum: 15", "double: 30", "tail: 42")
Invoke-KithCase "control"  -Expected @("n: 8", "total: 207", "either: 1")
Invoke-KithCase "loops"    -Expected @("sum: 10", "odds: 5", "walk: 6")
Invoke-KithCase "arrays"   -Expected @("first: 10", "second: 99", "filled0: 7", "walk: 139")
Invoke-KithCase "strings"  -Expected @("joined: hello!", "head: hello", "ordered: -1")
Invoke-KithCase "math"     -Expected @("sqrt: 3.000000000", "sin90: 1.000000000", "pi_value: 3.14")
Invoke-KithCase "structs"  -Expected @("x: 10", "y2: 99", "speed: 1.500000000")
Invoke-KithCase "files"    -Expected @("write: 1", "text: hello", "missing: 0")
Invoke-KithCase "modules"  -Expected @("sum: 30", "double: 60")
Invoke-KithCase "params"   -Expected @("sum: 15", "mix: 16.000000000")

$InvalidSource = Join-Path $PSScriptRoot "_invalid.kth"
try {
    Set-Content -Path $InvalidSource -Value @(
        "func main() {",
        "    output.line(missing_value)",
        "}"
    )
    $Previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $DiagnosticLog = & $Compiler --check $InvalidSource 2>&1 | Out-String
    $DiagnosticExit = $LASTEXITCODE
    $ErrorActionPreference = $Previous
    if ($DiagnosticExit -eq 0) { throw "Invalid input unexpectedly passed --check." }
    if ($DiagnosticLog -notmatch 'K205') { throw "Diagnostic is missing the K205 code." }
    if (!$DiagnosticLog.Contains("help:")) { throw "Diagnostic did not include a hint." }
    Write-Host "[PASS] diagnostics include path, code and a hint" -ForegroundColor Green
}
finally {
    Remove-Item $InvalidSource -Force -ErrorAction SilentlyContinue
}

Remove-Item (Join-Path $Root "smoke_case.txt") -Force -ErrorAction SilentlyContinue

if ($Failures -ne 0) {
    Write-Host ($Failures.ToString() + " case(s) failed") -ForegroundColor Red
    exit 1
}
$global:LASTEXITCODE = 0
Write-Host ([Environment]::NewLine + "Kith tests passed.") -ForegroundColor Cyan
