$ErrorActionPreference = "Stop"

$Port = if ($args.Count -ge 1) { $args[0] } else { "COM6" }
$ProjectRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$Esptool = Join-Path $env:USERPROFILE ".platformio\packages\tool-esptoolpy\esptool.py"
$BootApp0 = Join-Path $env:USERPROFILE ".platformio\packages\framework-arduinoespressif32\tools\partitions\boot_app0.bin"
$BuildDir = Join-Path $ProjectRoot ".pio\build\m5stack-cardputer-adv"

Push-Location $ProjectRoot
try {
    $env:PLATFORMIO_SETTING_ENABLE_PROXY_STRICT_SSL = "false"
    python -m platformio run
    python $Esptool --chip esp32s3 --port $Port --baud 115200 --no-stub write_flash -z `
        0x0000 (Join-Path $BuildDir "bootloader.bin") `
        0x8000 (Join-Path $BuildDir "partitions.bin") `
        0xe000 $BootApp0 `
        0x10000 (Join-Path $BuildDir "firmware.bin")
}
finally {
    Pop-Location
}
