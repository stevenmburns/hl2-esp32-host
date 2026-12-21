# Tiny HTTP server for the ESP32-S3's onboard RGB LED (WS2812 on GPIO48).
#
#   GET  /led                      -> {"r": .., "g": .., "b": ..}
#   POST /led  {"r":255,"g":64}    -> set channels (missing ones keep their value)
#   POST /led  {"hex":"#ff8000"}   -> set from a hex colour
#
# WiFi credentials come from wifi_secrets.py on the board:
#   WIFI_SSID = "..."
#   WIFI_PASSWORD = "..."

import asyncio
import json
import time

import network
from machine import Pin
from neopixel import NeoPixel

LED_PIN = 48
HTTP_PORT = 80
MAX_BODY = 1024

np = NeoPixel(Pin(LED_PIN, Pin.OUT), 1)
color = [0, 0, 0]


def set_led(r, g, b):
    color[0], color[1], color[2] = r, g, b
    np[0] = (r, g, b)
    np.write()


def led_state():
    return {"r": color[0], "g": color[1], "b": color[2]}


def parse_color(body):
    """Return (r, g, b) from a JSON body; raises ValueError on bad input."""
    try:
        data = json.loads(body)
    except Exception:
        raise ValueError("body must be JSON")
    if not isinstance(data, dict):
        raise ValueError("body must be a JSON object")

    if "hex" in data:
        h = str(data["hex"]).lstrip("#")
        if len(h) != 6:
            raise ValueError("hex must look like #rrggbb")
        try:
            return int(h[0:2], 16), int(h[2:4], 16), int(h[4:6], 16)
        except ValueError:
            raise ValueError("hex must look like #rrggbb")

    if not any(k in data for k in ("r", "g", "b")):
        raise ValueError('give "r", "g", "b" or "hex"')
    out = []
    for i, k in enumerate(("r", "g", "b")):
        v = data.get(k, color[i])
        if not isinstance(v, int) or isinstance(v, bool) or not 0 <= v <= 255:
            raise ValueError(k + " must be an integer 0-255")
        out.append(v)
    return tuple(out)


def route(method, path, body):
    """Return (status line, JSON-able payload)."""
    path = path.split("?", 1)[0]
    if path != "/led":
        return "404 Not Found", {"error": "not found; use /led"}
    if method == "GET":
        return "200 OK", led_state()
    if method == "POST":
        try:
            set_led(*parse_color(body))
        except ValueError as e:
            return "400 Bad Request", {"error": str(e)}
        return "200 OK", led_state()
    return "405 Method Not Allowed", {"error": "use GET or POST"}


async def handle(reader, writer):
    try:
        try:
            request_line = await reader.readline()
            if not request_line:
                return
            # Read every header before replying even if the request is bad:
            # closing with unread input makes lwIP send a reset, not our reply.
            length = 0
            while True:
                line = await reader.readline()
                if line in (b"\r\n", b"\n", b""):
                    break
                key, _, value = line.decode().partition(":")
                if key.strip().lower() == "content-length":
                    length = int(value.strip())
            if length > MAX_BODY:
                while length > 0:  # discard the body so the reply arrives
                    chunk = await reader.read(min(length, 512))
                    if not chunk:
                        break
                    length -= len(chunk)
                status, payload = "413 Payload Too Large", {"error": "body too large"}
            else:
                body = await reader.readexactly(length) if length else b""
                method, path, _ = request_line.decode().split(" ", 2)
                status, payload = route(method, path, body)
        except Exception as e:
            status, payload = "400 Bad Request", {"error": "bad request: " + str(e)}

        text = json.dumps(payload) + "\n"
        writer.write(
            "HTTP/1.1 {}\r\nContent-Type: application/json\r\n"
            "Content-Length: {}\r\nConnection: close\r\n\r\n{}".format(
                status, len(text), text
            )
        )
        await writer.drain()
    finally:
        writer.close()
        await writer.wait_closed()


def connect_wifi(ssid, password, timeout_s=20):
    wlan = network.WLAN(network.STA_IF)
    wlan.active(True)
    if not wlan.isconnected():
        print("Connecting to", ssid, "...")
        wlan.connect(ssid, password)
        start = time.ticks_ms()
        while not wlan.isconnected():
            if time.ticks_diff(time.ticks_ms(), start) > timeout_s * 1000:
                raise RuntimeError("WiFi connect timed out (status {})".format(wlan.status()))
            time.sleep_ms(200)
    return wlan.ifconfig()[0]


async def main():
    from wifi_secrets import WIFI_SSID, WIFI_PASSWORD

    set_led(0, 0, 16)  # dim blue: connecting
    try:
        ip = connect_wifi(WIFI_SSID, WIFI_PASSWORD)
    except Exception:
        set_led(16, 0, 0)  # dim red: WiFi failed
        raise
    set_led(0, 16, 0)  # dim green: ready

    await asyncio.start_server(handle, "0.0.0.0", HTTP_PORT)
    print("LED server ready: http://{}/led".format(ip))
    while True:
        await asyncio.sleep(3600)


if __name__ == "__main__":
    asyncio.run(main())
