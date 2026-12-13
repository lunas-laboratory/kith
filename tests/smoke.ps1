param(
    [ValidateSet("native", "masm", "llvm")][string]$Backend = "masm",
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
Invoke-KithCase "control"  -Expected @("n: 8", "total: 207", "either: 1", "words: 4")
Invoke-KithCase "args"     -Expected @("host: localhost", "range: 10..20", "missing: [none]", "ok: 1 1 1",
                                       "through: 10")
Invoke-KithCase "loops"    -Expected @("sum: 10", "odds: 5", "walk: 6")
Invoke-KithCase "arrays"   -Expected @("first: 10", "second: 99", "filled0: 7", "walk: 139")
Invoke-KithCase "strings"  -Expected @("joined: hello!", "head: hello", "ordered: -1",
                                       "chars: h d", "built: a-b-c-",
                                       "label: items: 3, ratio: 1.5, tag: hello (32)", "rows: 4 one|two||four", "file rows: 3 a|b|c")
Invoke-KithCase "math"     -Expected @("sqrt: 3.0", "sin90: 1.0", "pi_value: 3.14")
Invoke-KithCase "structs"  -Expected @("x: 10", "y2: 99", "speed: 1.5")
Invoke-KithCase "files"    -Expected @("write: 1", "text: hello", "missing: 0", "listed: 1", "cpu known: 1")
Invoke-KithCase "modules"  -Expected @("sum: 30", "double: 60")
Invoke-KithCase "params"   -Expected @("sum: 15", "mix: 16.0")
Invoke-KithCase "bitwise"  -Expected @("and: 10", "or: 171", "xor: 85", "not: -171", "shl: 2720",
                                       "sar: -11", "shr: 15", "wrap: 1", "prec: 1",
                                       "mask: -4294967296", "fnv: 1748694682")
Invoke-KithCase "compound" -Expected @("total: 5", "element: 43", "steps: 12", "int: 3 -3",
                                       "float: 3.5", "saturate: 9223372036854775807")
Invoke-KithCase "globals"  -Expected @("visits: 2", "hello, ada and 2 more", "origin.x: 6 scale: 5.0",
                                       "calls: 5", "shadow: 100 total: 7", "numbers: 2 4 6")
Invoke-KithCase "maps"     -Expected @("bob: 42 size: 3", "has: 1 0 get: -1", "ada=36 bob=42 cleo=29",
                                       "remove: 1 0", "order: bob,cleo,ada", "words: 3 2 1",
                                       "prices: 2.25 3.5 1.0", "notes: filled",
                                       "many: 4975 41610885000 0 0 90601", "built key: 1", "exit: 1",
                                       "run: 7", "first", "second", "code: 0", "output: [captured] empty: []",
                                       "updates: 6 1 33.0 103 100 93 8")
Invoke-KithCase "nested"   -Expected @("grid: 81 40 3", "words: bc", "matrix: 1.0 0.5", "ada: roll 2 7 0",
                                       "a=apple+avocado b=bean+beet c=corn", "pear 6 0 1", "same list: 102 99 102 5", "slots: 5 0 77 new",
                                       "tree: 10 1", "decimals: 1.0 3.0 1.0 2.5 0.0",
                                       "values: 1.0 1.5 2.0", "deep: 84", "parts: 2 4 9 4 2", "step0 step1", "together: 3781 roll499 500 25747")
Invoke-KithCase "memory"   -Expected @("write: 1111", "read: 77 5 4464 44 77", "floats: 1 1.5 1 2.0", "find: 1 0", "module: 1 listed: 1", "invalid: 0 0 0", "close: 1 0", "protect: 4 2 4")
Invoke-KithCase "passing"  -Expected @("first: ada linus", "sum: 3.5", "point: 42 210", "labels: n0-n1-n2")
Invoke-KithCase "free"     -Expected @("grid: 6 r1c2", "names: a1 new c3", "ages: 9 4", "pet: rex2 c",
    "text freed twice", "together: 20000", "rounds: 14000")
Invoke-KithCase "together" -Expected @("primes: 17984", "best: 99 first: 35 last: 949", "shared list: 2 2 1", "i: 3",
                                       "maps: 996 997 999001 1000002 668 <2581", "one list: 601 1 135450",
                                       "grid: 10206 65 5 40068 4", "method push: 100 0 198", "nested: 1 431964")
if ($Backend -ne "masm") {
    Invoke-KithCase "attempt" -Expected @("sold 3 of 0", "skipped: not enough of item 1", "sold 1 of 2",
        "skipped: not enough of item 0", "stock: 2 2 6 total 60",
        "caught: list position 10 is outside the list of length 5", "after error: 3 0 0",
        "after visit: 4 1 visit 6", "pay: ben cannot pay 50", "money: 70 35", "pick: 2 -1", "loop: 16",
        "nested: outer at 12 now 0", "map: 0 36 1", "text: start 1.5", "big rolled back: 0",
        "big kept: 50000 49999", "together: 3434992", "grid: 0 0", "deep: 104 5", "memory: 11")
    $AttemptProgram = Join-Path $BuildDirectory "case-attempt.exe"
    if ((Test-Path $AttemptProgram) -and ((& $AttemptProgram 2>&1 | Out-String).Contains("hidden"))) {
        Write-Host "[FAIL] attempt (a failed attempt printed its output)" -ForegroundColor Red
        $Failures++
    }
}

$SingleSource = Join-Path $BuildDirectory "together_single.kth"
$SingleProgram = Join-Path $BuildDirectory "together_single.exe"
$TogetherProgram = Join-Path $BuildDirectory "case-together.exe"
(Get-Content (Join-Path $Root "tests\cases\together.kth")) -replace " together \{", " {" | Set-Content $SingleSource
$SingleBuild = & $Compiler --build $SingleSource -out $SingleProgram --force --backend $Backend --opt-level $OptLevel 2>&1 | Out-String
if ($LASTEXITCODE -eq 0) { $SingleExpected = & $SingleProgram | Out-String } else { $SingleExpected = "" }
$Different = 0
for ($Run = 0; $Run -lt 10; $Run++) {
    if ((& $TogetherProgram | Out-String) -cne $SingleExpected) { $Different++ }
}
if ($SingleExpected -ne "" -and $Different -eq 0) {
    Write-Host "[PASS] together matches the same loops without together" -ForegroundColor Green
} else {
    Write-Host ("[FAIL] together differs from the same loops without together (" + $Different + " of 10 runs)") -ForegroundColor Red
    Write-Host $SingleBuild
    $Failures++
}

Invoke-KithCase "net"      -Expected @("sent: 62", "status: 1", "length: 1", "body: 1")
Invoke-KithCase "match"    -Expected @("d0: zero", "d2: small", "d50: medium", "d100: large",
                                       "before stop: 2")
Invoke-KithCase "methods"  -Expected @("add: 1.0 3.0 3.162", "scaled: 2.0 4.0 4.472", "half: 0.5 1.0 1.118",
                                       "static: 3.0 6.0 6.708", "unit: 0.6 0.8 1.000",
                                       "pet 0: Rex the Dog knows 2", "pet 1: Tom the Cat knows 0",
                                       "pet 2: Tweety the Bird knows 1", "tricks: roll 1 0",
                                       "kinds: 1 2 10 1 []", "level: high", "tree: 10",
                                       "greet: hello ada! hi bob!hi bob!", "score ada: 3", "score bob: 7",
                                       "cells: 00=1 01=2 10=3 11=4", "text: a+b+c 2 kith 3",
                                       "show: [1, 2] Vec(x=1.0, y=2.5)",
                                       'Pet(name="Tom", kind=1, tricks=[])',
                                       'Node(value=1, children=[Node(value=2, children=[]), Node(value=3, children=[Node(value=4',
                                       "equal: 1 1 1 1 0", "named: Milou 10 Bird hello x!")
Invoke-KithCase "formats"  -Expected @("decimals: [3.14] [3] [3] [-0.00] [3.141590]",
                                       "width: [   3.142] [3.1     ] [  3.14   ] [   -42] [-42   ]",
                                       "groups: [1,234,567] [-1,234,567] [999] [1,234,567.89]",
                                       "bases: [7ff6a000] [0X7FF6A000] [11111111] [10] [ffffffffffffffff] [0b0]",
                                       "zeros: [0001234567] [-00042] [007] [0003.14]",
                                       "percent: [25.6%] [100.000000%] [50%]",
                                       "text: [   hi] [  hi  ] [hel] [ab  |]",
                                       "large: [100000000000000000000.0] [123456789012345680]",
                                       "row: tea       2.50", "row: cake     12.25", "loop: 16398",
                                       "built: 2000 56789 [abc 80000 3000")
Invoke-KithCase "literals" -Expected @("mb: 3145728", "name: kith", "neg: -2.5",
                                       "sep: 1000000", "bin: 15", "exp: 1500.0",
                                       "braces: {x}", "hex: KI")

$BusySource = Join-Path $BuildDirectory "busy_port.kth"
$BusyProgram = Join-Path $BuildDirectory "busy_port.exe"
Set-Content -Path $BusySource -Value @(
    "first = net.listen(18433)",
    "second = net.listen(18433)",
    'output.line("still running")'
)
& $Compiler --build $BusySource -out $BusyProgram --force --backend $Backend --opt-level $OptLevel 2>&1 | Out-Null
$PreviousPreference = $ErrorActionPreference
$ErrorActionPreference = "Continue"
$BusyLog = & $BusyProgram 2>&1 | Out-String
$BusyExit = $LASTEXITCODE
$ErrorActionPreference = $PreviousPreference
if ($BusyExit -eq 1 -and $BusyLog.Contains("cannot listen on port 18433") -and !$BusyLog.Contains("still running")) {
    Write-Host "[PASS] busy port stops" -ForegroundColor Green
} else {
    Write-Host ("[FAIL] busy port stops (exit " + $BusyExit + ")") -ForegroundColor Red
    Write-Host $BusyLog
    $Failures++
}

$DivideSource = Join-Path $BuildDirectory "divide.kth"
$DivideProgram = Join-Path $BuildDirectory "divide.exe"
Set-Content -Path $DivideSource -Value @(
    "count = 0",
    "output.line(10 / count)",
    'output.line("still running")'
)
& $Compiler --build $DivideSource -out $DivideProgram --force --backend $Backend --opt-level $OptLevel 2>&1 | Out-Null
$PreviousPreference = $ErrorActionPreference
$ErrorActionPreference = "Continue"
$DivideLog = & $DivideProgram 2>&1 | Out-String
$DivideExit = $LASTEXITCODE
$ErrorActionPreference = $PreviousPreference
if ($DivideExit -eq 1 -and $DivideLog.Contains("divide.kth:2:16: error: division by zero") -and !$DivideLog.Contains("still running")) {
    Write-Host "[PASS] division by zero stops" -ForegroundColor Green
} else {
    Write-Host ("[FAIL] division by zero stops (exit " + $DivideExit + ")") -ForegroundColor Red
    Write-Host $DivideLog
    $Failures++
}

$CommentSource = Join-Path $BuildDirectory "comments.kth"
$CommentProgram = Join-Path $BuildDirectory "comments.exe"
Set-Content -Path $CommentSource -Value @(
    "x = 1 .// line",
    "/* block /* nested */ still a block */",
    'output.line("comments: {x}")'
)
$CommentBuild = & $Compiler --build $CommentSource -out $CommentProgram --force --backend $Backend --opt-level $OptLevel 2>&1 | Out-String
if ($LASTEXITCODE -eq 0 -and ((& $CommentProgram | Out-String).Trim() -eq "comments: 1")) {
    Write-Host "[PASS] comments" -ForegroundColor Green
} else {
    Write-Host "[FAIL] comments" -ForegroundColor Red
    Write-Host $CommentBuild
    $Failures++
}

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
