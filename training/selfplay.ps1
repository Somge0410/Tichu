# Use a Python environment that already has NumPy, including when an MSYS Python
# occurs before the user's Windows Python on PATH.
$trainer = Join-Path $PSScriptRoot "selfplay.py"
$interpreters = Get-Command python.exe -CommandType Application -All -ErrorAction SilentlyContinue
foreach ($interpreter in $interpreters) {
    if ($interpreter.Source -like '*\Microsoft\WindowsApps\*') { continue }
    & $interpreter.Source -c "import numpy" 2>$null
    if ($LASTEXITCODE -eq 0) {
        & $interpreter.Source $trainer @args
        exit $LASTEXITCODE
    }
}
if (Get-Command py.exe -ErrorAction SilentlyContinue) {
    & py.exe -3 -c "import numpy" 2>$null
    if ($LASTEXITCODE -eq 0) {
        & py.exe -3 $trainer @args
        exit $LASTEXITCODE
    }
}
Write-Error "Install NumPy in a Python environment (python -m pip install numpy) and run this script again."
exit 1
