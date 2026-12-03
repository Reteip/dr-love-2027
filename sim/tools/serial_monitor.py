#!/usr/bin/env python3
"""Seriële monitor voor WLED: toont ruwe output plus elke paar seconden de wifi-status.

Gebruik: serial_monitor.py [poort] [--log bestand] [--interval s]
Getypte regels worden naar het bordje gestuurd (bv. {"on":false}).
"""
import argparse, glob, json, sys, threading, time
import serial

ap = argparse.ArgumentParser()
ap.add_argument("port", nargs="?")
ap.add_argument("--log", default="/tmp/drlove-serial.log")
ap.add_argument("--interval", type=float, default=3.0)
args = ap.parse_args()

port = args.port or next(iter(sorted(glob.glob("/dev/cu.usbmodem*"))), None)
if not port:
    sys.exit("Geen /dev/cu.usbmodem* gevonden")

log = open(args.log, "a", buffering=1)
lock = threading.Lock()


def out(line):
    stamp = time.strftime("%H:%M:%S")
    with lock:
        print(f"{stamp} {line}", flush=True)
        log.write(f"{stamp} {line}\n")


def wifi_summary(doc):
    info = doc.get("info", {})
    w = info.get("wifi", {})
    mode = "AP-modus" if w.get("ap") else "client"
    ip = info.get("ip") or "-"
    bssid = w.get("bssid") or "-"
    return (f"[status] {mode} | ip {ip} | bssid {bssid} | rssi {w.get('rssi')} dBm "
            f"| signaal {w.get('signal')}% | kanaal {w.get('channel')} "
            f"| uptime {info.get('uptime')} s | heap {info.get('freeheap')}")


def open_port():
    while True:
        try:
            s = serial.Serial(port, 115200, timeout=0.2)
            out(f"[monitor] verbonden met {port}")
            return s
        except serial.SerialException:
            time.sleep(1)


ser = open_port()


def poller():
    while True:
        time.sleep(args.interval)
        try:
            ser.write(b'{"v":true}')
        except Exception:
            pass


def stdin_reader():
    for line in sys.stdin:
        line = line.strip()
        if line:
            try:
                ser.write(line.encode())
                out(f"[verstuurd] {line}")
            except Exception as e:
                out(f"[fout] {e}")


threading.Thread(target=poller, daemon=True).start()
threading.Thread(target=stdin_reader, daemon=True).start()

buf = b""
last_status = None
while True:
    try:
        chunk = ser.read(4096)
    except (serial.SerialException, OSError):
        out("[monitor] verbinding kwijt (reset/herstart?), opnieuw verbinden...")
        try:
            ser.close()
        except Exception:
            pass
        ser = open_port()
        continue
    buf += chunk
    while b"\n" in buf:
        raw, buf = buf.split(b"\n", 1)
        text = raw.decode(errors="replace").strip()
        if not text:
            continue
        if text.startswith('{"state"'):
            try:
                summary = wifi_summary(json.loads(text))
                # Alleen tonen bij verandering (uptime/heap niet meegerekend)
                key = summary.split("| uptime")[0]
                if key != last_status:
                    out(summary)
                    last_status = key
                continue
            except json.JSONDecodeError:
                pass
        out(text)
