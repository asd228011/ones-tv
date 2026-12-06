param(
    [string]$Port = 'COM4',
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$Extra
)

# Requires ESP-IDF to be available in the environment (run the IDF export script,
# or open an "ESP-IDF" prompt first).
$ErrorActionPreference = 'Continue'
Push-Location $PSScriptRoot
try {
    & idf.py -p $Port flash @Extra
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
