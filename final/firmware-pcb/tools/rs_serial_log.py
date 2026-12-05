#!/usr/bin/env python3
"""
RehabSense serial logger: a Serial Monitor that records everything.

Use it instead of the Arduino IDE Serial Monitor while testing (close the IDE's
monitor first: only one program can hold the COM port). It shows the board's
output, lets you type commands exactly as in the IDE, and saves a test session:

    final/firmware-pcb/test-logs/<date>-<time>_<label>/
        session.log      every line, with seconds since the logger started,
                         plus your :step / :note markers and what you typed
        raw_emg_01.csv   one file per raw EMG capture (er / erb in rehabsense_v7,
                         d view in bringup_3_emg): n, ch1_mv, ch2_mv, ...
        imu_01.csv       one file per IMU capture (ir in rehabsense_v7)
        plot_01.csv      live plotter output (p, and p + l), saved but not printed
                         unless you start with --show-plot

Install once:   py -m pip install pyserial
Run:            py rs_serial_log.py --label imu_bringup
                py rs_serial_log.py --port COM7 --label full_system

Commands typed at the prompt go to the board, except these local ones:
    :step <name>   mark the start of a test step (e.g. :step 1.2 imu_flat)
    :note <text>   write a note into the log (what you did, what you felt)
    :reset         reboot the board (same as the RESET button) to capture the boot banner
    :quit          stop logging (Ctrl+C works too)

If the board reboots or you unplug it, the logger waits and reconnects by itself.
To flash new firmware: :quit first (or the upload fails because the port is busy).
"""
import argparse
import datetime as dt
import os
import queue
import re
import sys
import threading
import time

try:
    import serial
    import serial.tools.list_ports
except ImportError:
    sys.exit("pyserial is missing. Install it with:  py -m pip install pyserial")

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_OUT = os.path.normpath(os.path.join(HERE, "..", "test-logs"))
ESPRESSIF_VID = 0x303A
PLOT_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*:-?[\d.]+(\s|$)")


def find_port():
    ports = list(serial.tools.list_ports.comports())
    for p in ports:                                   # the XIAO's native USB
        if p.vid == ESPRESSIF_VID:
            return p.device
    for p in ports:
        d = (p.description or "").lower()
        if "jtag" in d or "esp32" in d or "xiao" in d:
            return p.device
    return None


class Session:
    def __init__(self, out_dir, label):
        stamp = dt.datetime.now().strftime("%Y%m%d-%H%M%S")
        safe = re.sub(r"[^A-Za-z0-9_.-]+", "_", label).strip("_") or "session"
        self.dir = os.path.join(out_dir, f"{stamp}_{safe}")
        os.makedirs(self.dir, exist_ok=True)
        self.log = open(os.path.join(self.dir, "session.log"), "w", encoding="utf-8", buffering=1)
        self.t0 = time.time()
        self.counts = {}
        self.cur = None            # (kind, file, lines)
        self.plot = None
        self.plot_cols = None
        self.lock = threading.Lock()

    def ts(self):
        return f"{time.time() - self.t0:9.3f}"

    def write_log(self, text):
        with self.lock:
            self.log.write(f"[{self.ts()}] {text}\n")

    def _open(self, kind, header):
        n = self.counts.get(kind, 0) + 1
        self.counts[kind] = n
        path = os.path.join(self.dir, f"{kind}_{n:02d}.csv")
        f = open(path, "w", encoding="utf-8", buffering=1 << 16)
        f.write("host_s," + (header or "data") + "\n")   # host_s lines up with :note / :step times
        self.write_log(f"# [logger] {kind} capture -> {os.path.basename(path)}")
        return [kind, f, 0, path]

    def close_capture(self):
        if self.cur:
            kind, f, lines, path = self.cur
            f.close()
            self.write_log(f"# [logger] {os.path.basename(path)} closed, {lines} rows")
            print(f"  [logger] saved {lines} rows to {os.path.basename(path)}")
            self.cur = None

    def line(self, s):
        """Route one line from the board. Returns True if it should be echoed."""
        if s.startswith("R,") or s.startswith("I,"):
            kind = "raw_emg" if s[0] == "R" else "imu"
            if not self.cur or self.cur[0] != kind:
                self.close_capture()
                hdr = self.pending_header.get(kind) if hasattr(self, "pending_header") else None
                self.cur = self._open(kind, hdr)
            self.cur[1].write(self.ts().strip() + "," + s[2:] + "\n")
            self.cur[2] += 1
            if self.cur[2] % 2000 == 0:
                print(f"  [logger] {self.cur[0]}: {self.cur[2]} rows...", flush=True)
            return False
        # Anything else ends a running capture
        if self.cur:
            self.close_capture()
        self.write_log(s)
        m = re.search(r"cols=(\S+)", s)
        if s.startswith("# RAWSTART") and m:
            self.pending_header = getattr(self, "pending_header", {})
            self.pending_header["raw_emg"] = m.group(1)
        if s.startswith("# IMUSTART") and m:
            self.pending_header = getattr(self, "pending_header", {})
            self.pending_header["imu"] = m.group(1)
        if PLOT_RE.match(s):                          # plotter line -> plot csv
            pairs = [kv.split(":", 1) for kv in s.split() if ":" in kv]
            cols = [k for k, _ in pairs]
            if self.plot is None or cols != self.plot_cols:
                if self.plot:
                    self.plot.close()
                n = self.counts.get("plot", 0) + 1
                self.counts["plot"] = n
                self.plot = open(os.path.join(self.dir, f"plot_{n:02d}.csv"), "w", encoding="utf-8")
                self.plot.write("host_s," + ",".join(cols) + "\n")
                self.plot_cols = cols
            self.plot.write(self.ts().strip() + "," + ",".join(v for _, v in pairs) + "\n")
            self.plot_rows = getattr(self, "plot_rows", 0) + 1
            if getattr(self, "quiet_plot", True):
                if self.plot_rows % 500 == 1:
                    print(f"  [logger] plotter data -> {os.path.basename(self.plot.name)} ({self.plot_rows} rows, not shown; --show-plot to print)", flush=True)
                return False
            return True
        return True

    def close(self):
        self.close_capture()
        if self.plot:
            self.plot.close()
        self.write_log("# [logger] session closed")
        self.log.close()


def open_port(name, dtr):
    s = serial.Serial()
    s.port = name
    s.baudrate = 115200
    s.timeout = 0.1
    s.rts = False          # RTS high with DTR low resets the ESP32-S3: keep it low
    s.dtr = dtr
    s.open()
    try:
        s.dtr = dtr        # re-send the line state (Windows usbser.sys)
    except (OSError, serial.SerialException):
        pass
    return s


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", help="COM port (default: find the XIAO automatically)")
    ap.add_argument("--label", default="session", help="name for this session's folder")
    ap.add_argument("--out", default=DEFAULT_OUT, help="where session folders go")
    ap.add_argument("--dtr", action="store_true", help="assert DTR (try this if the board prints nothing)")
    ap.add_argument("--show-plot", action="store_true", help="also print plotter lines (they are always saved to plot_XX.csv)")
    ap.add_argument("--quiet-plot", action="store_true", help=argparse.SUPPRESS)   # old name, now the default
    a = ap.parse_args()

    sess = Session(a.out, a.label)
    sess.quiet_plot = not a.show_plot
    print(f"Logging to {sess.dir}")
    print("Type board commands as usual. Local: :step <name>  :note <text>  :reset  :quit")
    sess.write_log(f"# [logger] started, label={a.label}")

    typed = queue.Queue()
    stop = threading.Event()

    def reader():
        while not stop.is_set():
            try:
                typed.put(input())
            except (EOFError, KeyboardInterrupt):
                typed.put(":quit")
                return

    threading.Thread(target=reader, daemon=True).start()

    ser = None
    buf = b""
    last_wait_msg = 0
    try:
        while not stop.is_set():
            if ser is None:                                # connect / reconnect
                name = a.port or find_port()
                try:
                    if not name:
                        raise serial.SerialException("no XIAO found")
                    ser = open_port(name, a.dtr)
                    sess.write_log(f"# [logger] connected to {name}")
                    print(f"  [logger] connected to {name}")
                except (serial.SerialException, OSError) as e:
                    ser = None
                    if time.time() - last_wait_msg > 5:
                        print(f"  [logger] waiting for the board ({e})...")
                        last_wait_msg = time.time()
                    time.sleep(0.3)

            while not typed.empty():                       # what the user typed
                cmd = typed.get().strip()
                if not cmd:
                    continue
                if cmd.startswith(":"):
                    word, _, rest = cmd[1:].partition(" ")
                    if word in ("q", "quit", "exit"):
                        stop.set()
                    elif word == "step":
                        sess.write_log(f"# ===== STEP {rest} =====")
                        print(f"  [logger] step: {rest}")
                    elif word == "note":
                        sess.write_log(f"# NOTE {rest}")
                        print("  [logger] noted")
                    elif word == "reset" and ser:
                        sess.write_log("# [logger] reset board")
                        # Windows' usbser.sys only sends a line-state change when DTR is
                        # written, so re-write DTR after each RTS change (as esptool does).
                        try:
                            ser.dtr = False
                            ser.rts = True
                            ser.dtr = ser.dtr
                            time.sleep(0.2)
                            ser.rts = False
                            ser.dtr = ser.dtr
                        except (OSError, serial.SerialException):
                            pass
                        print("  [logger] reset sent. If no boot text appears in ~3 s, press the XIAO's R button")
                    else:
                        print("  [logger] local commands: :step <name>  :note <text>  :reset  :quit")
                    continue
                sess.write_log(f"> {cmd}")
                if ser:
                    try:
                        ser.write((cmd + "\n").encode())
                    except (serial.SerialException, OSError):
                        pass
                else:
                    print("  [logger] board not connected; command not sent")

            if ser is None:
                continue
            try:
                chunk = ser.read(4096)
            except (serial.SerialException, OSError, TypeError):
                sess.write_log("# [logger] port lost (board reset or unplugged), reconnecting")
                print("  [logger] port lost, reconnecting...")
                try:
                    ser.close()
                except Exception:
                    pass
                ser = None
                buf = b""
                continue
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                s = raw.decode("utf-8", "replace").rstrip("\r")
                if sess.line(s):
                    print(s, flush=True)
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        if ser:
            ser.close()
        sess.close()
        print(f"Saved session to {sess.dir}")


if __name__ == "__main__":
    main()
