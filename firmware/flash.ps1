# Flash the OneS TV image. Bootloader and partition table must be written too:
# this project has its own layout, so the old firmware's table cannot be reused.
# The board has no reset line, so the operator flips the power switch into
# download mode and this loops until esptool can sync.
param(
    [string]$Port = 'COM4',
    [int]$Attempts = 90,
    [int]$DelaySeconds = 4
)

$ErrorActionPreference = 'Continue'

$proj = 'C:\Users\asd22\Documents\deepseek-harness\default-workspace\ones_tv'
$env:TEMP = "$proj\tmp"
$env:TMP = $env:TEMP
$esptool = 'C:\Users\asd22\Documents\deepseek-harness\default-workspace\esptool.exe'

$boot = "$proj\build\bootloader\bootloader.bin"
$table = "$proj\build\partition_table\partition-table.bin"
$app = "$proj\build\ones_tv.bin"
foreach ($f in @($boot, $table, $app)) {
    if (-not (Test-Path $f)) { throw "missing $f" }
}

for ($i = 1; $i -le $Attempts; $i++) {
    $out = & $esptool --chip esp32s2 -p $Port -b 115200 --no-stub `
        --before no-reset --after no-reset --connect-attempts 1 `
        write-flash -z 0x1000 $boot 0x8000 $table 0x20000 $app 2>&1 | Out-String

    if ($out -match 'Wrote \d+ bytes' -and $out -match 'Hash of data verified') {
        "FLASH_OK attempt=$i"
        $out -split "`n" | Select-String -Pattern 'Wrote|Hash of data' | ForEach-Object { $_.Line.Trim() }
        exit 0
    }
    if ($out -match 'Failed to connect|No serial data') {
        Write-Output ("attempt {0}: waiting for download mode" -f $i)
    } else {
        Write-Output ("attempt {0}: {1}" -f $i, (($out -split "`n" | Where-Object { $_.Trim() } | Select-Object -Last 1)))
    }
    Start-Sleep -Seconds $DelaySeconds
}

Write-Output 'FLASH_TIMEOUT'
exit 1
