param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$IdfArgs
)

# Requires ESP-IDF to be available in the environment (run the IDF export script,
# or open an "ESP-IDF" prompt first). Everything else is relative to this folder.
$ErrorActionPreference = 'Continue'
Push-Location $PSScriptRoot
try {
    & idf.py @IdfArgs
    exit $LASTEXITCODE
} finally {
    Pop-Location
}
