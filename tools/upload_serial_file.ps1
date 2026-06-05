$ErrorActionPreference = "Stop"

if ($args.Count -lt 2) {
    Write-Host "Usage: tools\upload_serial_file.ps1 COM6 local-file [/Musics/name.m4a]"
    exit 1
}

$Port = $args[0]
$LocalFile = (Resolve-Path $args[1]).Path
$RemotePath = if ($args.Count -ge 3) { $args[2] } else { "/Musics/" + [IO.Path]::GetFileName($LocalFile) }

@"
import os
import time
import serial
from serial import SerialException

port = r"$Port"
local_file = r"$LocalFile"
remote_path = r"$RemotePath"
size = os.path.getsize(local_file)

with serial.Serial(port, 115200, timeout=0.2, write_timeout=5) as ser:
    ser.dtr = True
    ser.rts = False
    time.sleep(1.0)
    ser.reset_input_buffer()
    ser.write(f"PUT {remote_path} {size}\n".encode("ascii"))
    ser.flush()

    deadline = time.time() + 10
    text = ""
    while time.time() < deadline and "PUT READY" not in text:
        data = ser.read(4096)
        if data:
            decoded = data.decode("utf-8", errors="replace")
            print(decoded, end="")
            text += decoded
    if "PUT READY" not in text:
        raise SystemExit("Device did not enter PUT READY state")

    sent = 0
    with open(local_file, "rb") as f:
        while True:
            chunk = f.read(128)
            if not chunk:
                break
            ser.write(chunk)
            ser.flush()
            sent += len(chunk)
            if sent % 16384 == 0 or sent == size:
                print(f"\nSent {sent}/{size}")
            time.sleep(0.03)

    deadline = time.time() + 40
    text = ""
    while time.time() < deadline:
        try:
            data = ser.read(4096)
        except SerialException as exc:
            print(f"\nSerial read error: {exc}")
            break
        if data:
            decoded = data.decode("utf-8", errors="replace")
            print(decoded, end="")
            text += decoded
            if "PUT OK" in text:
                break
    if "PUT OK" not in text:
        raise SystemExit("Upload did not complete")
"@ | python -
