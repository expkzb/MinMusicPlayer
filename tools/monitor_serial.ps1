$ErrorActionPreference = "Stop"

$Port = if ($args.Count -ge 1) { $args[0] } else { "COM6" }
$Seconds = if ($args.Count -ge 2) { [int]$args[1] } else { 60 }

@"
import time
import serial
from serial import SerialException

port = r"$Port"
seconds = $Seconds
print(f"Listening on {port} for {seconds}s...")
try:
    with serial.Serial(port, 115200, timeout=0.2) as ser:
        ser.dtr = True
        ser.rts = False
        start = time.time()
        while time.time() - start < seconds:
            try:
                data = ser.read(4096)
            except SerialException as exc:
                print(f"\nSerial read error: {exc}")
                break
            if data:
                print(data.decode("utf-8", errors="replace"), end="")
finally:
    print("\nDone.")
"@ | python -
