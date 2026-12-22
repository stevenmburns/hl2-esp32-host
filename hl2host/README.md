# hl2host

Standalone ESP32-S3 host for a Hermes-Lite 2 over HPSDR Protocol 1 (an
MIT-licensed clean implementation; Quisk is only used as a behavioural
reference). Goal: SSB receive and transmit with a frequency readout on I2C,
no PC.

Current step: join WiFi and find the HL2 by discovery broadcast.

## Build and flash

```
. ~/esp/esp-idf/export.sh          # ESP-IDF v6.1.1
cp main/wifi_secrets.example.h main/wifi_secrets.h   # then edit
idf.py build
idf.py -p /dev/ttyACM0 flash monitor                 # Ctrl+] exits monitor
```

The HL2 must be reachable from the ESP32's WiFi network (HL2 wired into the
same router). Discovery is sent to 255.255.255.255 and the subnet broadcast.

## Tests

Protocol packet helpers (`main/hl2_proto.c`) have host unit tests:

```
make -C test
```
