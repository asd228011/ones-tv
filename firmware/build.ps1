param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$IdfArgs
)

$ErrorActionPreference = 'Continue'

$tools = 'C:\Users\asd22\Documents\deepseek-harness\default-workspace\tools\espressif\tools'
$envpy = 'C:\Users\asd22\Documents\deepseek-harness\default-workspace\tools\espressif\python_env\idf6.0_py3.12_env'

$env:IDF_PATH            = 'D:\esp-idf-6.0.1'
$env:IDF_TOOLS_PATH      = 'C:\Users\asd22\Documents\deepseek-harness\default-workspace\tools\espressif'
$env:IDF_PYTHON_ENV_PATH = $envpy
$env:ESP_IDF_VERSION     = '6.0'
$env:ESP_ROM_ELF_DIR     = "$tools\esp-rom-elfs\20241011"

$extra = @(
    "$tools\xtensa-esp-elf\esp-15.2.0_20251204\xtensa-esp-elf\bin"
    "$tools\cmake\4.0.3\bin"
    "$tools\ninja\1.12.1"
    "$tools\ccache\4.12.1"
    "$tools\idf-exe\1.0.3"
    "$envpy\Scripts"
    'D:\esp-idf-6.0.1\tools'
)
$env:PATH = ($extra -join ';') + ';' + $env:PATH

$proj = 'C:\Users\asd22\Documents\deepseek-harness\default-workspace\ones_tv'
$tmp  = "$proj\tmp"
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$env:TEMP = $tmp
$env:TMP  = $tmp

# This toolchain cannot resolve its own C++ <bits/...> headers through the
# built-in search list; feed the variant directory in explicitly.
$cxxInc = ($tools + '/xtensa-esp-elf/esp-15.2.0_20251204/xtensa-esp-elf/xtensa-esp-elf/include/c++/15.2.0/xtensa-esp-elf/esp32s2/no-rtti') -replace '\\','/'

if ($IdfArgs.Count -eq 0) { $IdfArgs = @('build') }

Push-Location $proj
try {
    & "$envpy\Scripts\python.exe" 'D:\esp-idf-6.0.1\tools\idf.py' `
        -B "$proj\build" `
        -D "IDF_TARGET=esp32s2" `
        -D "SDKCONFIG=$proj\sdkconfig" `
        -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults" `
        -D "CMAKE_CXX_FLAGS=-isystem $cxxInc" `
        @IdfArgs
    $code = $LASTEXITCODE
}
finally {
    Pop-Location
}
exit $code
