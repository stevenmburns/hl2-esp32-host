# hl2host

Standalone ESP32-S3 host for a Hermes-Lite 2 over HPSDR Protocol 1 (an
MIT-licensed clean implementation; Quisk is only used as a behavioural
reference). Goal: SSB receive and transmit with a frequency readout on I2C,
no PC.

Current step: join WiFi, find the HL2 by discovery, stream 48 kHz RX I/Q,
and log packet rate, loss, reordering and the measured signal level and
frequency once a second.

## Build and flash

```
. ~/esp/esp-idf/export.sh          # ESP-IDF v6.1.1
cp main/wifi_secrets.example.h main/wifi_secrets.h   # then edit
idf.py build
idf.py -p /dev/ttyACM0 flash monitor                 # Ctrl+] exits monitor
```

The HL2 must be reachable from the ESP32's WiFi network (HL2 wired into the
same router). Discovery is sent to 255.255.255.255 and the subnet broadcast.

## Testing without the radio

`tools/fake_hl2.py` stands in for the HL2 on the LAN (run it on a machine on
the same network as the ESP32). It answers discovery, decodes the host's C&C,
and streams a carrier at 14.201 MHz, which the default 14.200 MHz tuning shows
as +1000 Hz. `--drop-every N` skips packets to check loss counting.

```
python3 tools/fake_hl2.py [--tone HZ] [--drop-every N]
```

## Tests

Protocol packet helpers (`main/hl2_proto.c`) have host unit tests, checked
against packets encoded by the independent Python fake:

```
make -C test
```
