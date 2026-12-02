"""PySide6 control UI for the voice-cue LED board.

Requires: pip install PySide6

Host -> board:  0xFF, cmd      (cmd: 0x01 blue, 0x02 red, 0x03 green)
Board -> host:  0xFF, event    (0x10 speech detected, 0x11 cue timed out)

While a cue is active the cue buttons are disabled. They are re-enabled when the
board reports speech detected or a timeout, or when the safety watchdog expires.
"""
import sys
from datetime import datetime

from PySide6.QtCore import QIODevice, QTimer
from PySide6.QtSerialPort import QSerialPort, QSerialPortInfo
from PySide6.QtWidgets import (
    QApplication,
    QComboBox,
    QHBoxLayout,
    QLabel,
    QPlainTextEdit,
    QPushButton,
    QVBoxLayout,
    QWidget,
)

# ---- Protocol constants (keep in sync with the firmware) ----
START = 0xFF
CUES = {"Blue": 0x01, "Red": 0x02, "Green": 0x03}
EVT_DETECTED = 0x10
EVT_TIMEOUT = 0x11

DEFAULT_PORT = "COM9"
DEFAULT_BAUD = 115200
FIRMWARE_TIMEOUT_MS = 15000  # worst-case cue length = (TIMEOUT_FRAMES + MAX_LINE_FRAMES) * 20 ms
WATCHDOG_MARGIN_MS = 1500    # extra wait before giving up on a lost event packet


def button_style(color: str) -> str:
    return (
        f"QPushButton {{background:{color}; color:white; font-weight:bold; font-size:16px;}}"
        "QPushButton:disabled {background:#999; color:#ddd;}"
    )


BUTTON_STYLES = {
    "Blue": button_style("#1f6feb"),
    "Red": button_style("#d1242f"),
    "Green": button_style("#1a7f37"),
}

STATUS_STYLES = {
    "Ready": "background:#555; color:white;",
    "Waiting": "background:#e0a000; color:black;",
    "Detected": "background:#2e9e4f; color:white;",
    "Timeout": "background:#c0392b; color:white;",
    "NoResponse": "background:#8e44ad; color:white;",
}


class MainWindow(QWidget):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("Voice Cue Control")
        self.port = QSerialPort(self)
        self.rx = bytearray()
        self.cue_active = False

        self.watchdog = QTimer(self)
        self.watchdog.setSingleShot(True)
        self.watchdog.timeout.connect(self.on_watchdog)

        # --- connection row ---
        self.port_box = QComboBox()
        self.port_box.setEditable(True)
        self.baud_box = QComboBox()
        self.baud_box.setEditable(True)
        for b in (9600, 57600, 115200, 230400, 460800, 921600):
            self.baud_box.addItem(str(b))
        self.baud_box.setCurrentText(str(DEFAULT_BAUD))
        self.refresh_btn = QPushButton("Refresh")
        self.connect_btn = QPushButton("Connect")

        top = QHBoxLayout()
        top.addWidget(QLabel("Port"))
        top.addWidget(self.port_box, 1)
        top.addWidget(self.refresh_btn)
        top.addWidget(QLabel("Baud"))
        top.addWidget(self.baud_box)
        top.addWidget(self.connect_btn)

        # --- status ---
        self.status = QLabel()
        self.status.setMinimumHeight(48)

        # --- cue buttons ---
        self.cue_buttons = {}
        cue_row = QHBoxLayout()
        for name, cmd in CUES.items():
            btn = QPushButton(f"{name} cue")
            btn.setMinimumHeight(56)
            btn.setStyleSheet(BUTTON_STYLES[name])
            btn.clicked.connect(lambda _checked=False, n=name, c=cmd: self.send_cue(n, c))
            cue_row.addWidget(btn)
            self.cue_buttons[name] = btn

        # --- log ---
        self.log = QPlainTextEdit()
        self.log.setReadOnly(True)
        self.log.setMaximumBlockCount(1000)

        layout = QVBoxLayout(self)
        layout.addLayout(top)
        layout.addWidget(self.status)
        layout.addLayout(cue_row)
        layout.addWidget(self.log, 1)

        # --- wiring ---
        self.refresh_btn.clicked.connect(self.refresh_ports)
        self.connect_btn.clicked.connect(self.toggle_connection)
        self.port.readyRead.connect(self.on_ready_read)
        self.port.errorOccurred.connect(self.on_error)

        self.set_status("Ready")
        self.refresh_ports()
        self.update_enabled()

    # ---------- helpers ----------
    def set_status(self, key: str, detail: str = ""):
        labels = {
            "Ready": "Ready",
            "Waiting": "Cue active - waiting for speech",
            "Detected": "Speech detected",
            "Timeout": "Timed out - no speech",
            "NoResponse": "No response from board",
        }
        text = labels[key] + (f" ({detail})" if detail else "")
        self.status.setText(f"  {text}")
        self.status.setStyleSheet(
            "font-size:18px; font-weight:bold; padding:6px;" + STATUS_STYLES[key]
        )

    def log_line(self, text: str):
        stamp = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        self.log.appendPlainText(f"[{stamp}] {text}")

    def update_enabled(self):
        connected = self.port.isOpen()
        for btn in self.cue_buttons.values():
            btn.setEnabled(connected and not self.cue_active)
        self.port_box.setEnabled(not connected)
        self.baud_box.setEnabled(not connected)
        self.refresh_btn.setEnabled(not connected)
        self.connect_btn.setText("Disconnect" if connected else "Connect")

    def reset_cue_state(self):
        self.watchdog.stop()
        self.cue_active = False

    # ---------- connection ----------
    def refresh_ports(self):
        current = self.port_box.currentText() or DEFAULT_PORT
        self.port_box.clear()
        for info in QSerialPortInfo.availablePorts():
            self.port_box.addItem(info.portName())
        self.port_box.setCurrentText(current)

    def toggle_connection(self):
        if self.port.isOpen():
            self.port.close()
            self.reset_cue_state()
            self.set_status("Ready")
            self.log_line("Disconnected")
        else:
            self.port.setPortName(self.port_box.currentText().strip())
            self.port.setBaudRate(int(self.baud_box.currentText()))
            if self.port.open(QIODevice.ReadWrite):
                self.rx.clear()
                self.log_line(
                    f"Connected to {self.port.portName()} @ {self.port.baudRate()}"
                )
            else:
                self.log_line(f"Could not open port: {self.port.errorString()}")
        self.update_enabled()

    def on_error(self, err):
        if err == QSerialPort.SerialPortError.ResourceError:
            self.log_line("Port lost (device unplugged?)")
            self.port.close()
            self.reset_cue_state()
            self.set_status("NoResponse", "port lost")
            self.update_enabled()

    # ---------- sending ----------
    def send_cue(self, name: str, cmd: int):
        pkt = bytes([START, cmd])
        self.port.write(pkt)
        self.log_line(f"TX {name} cue: {pkt.hex(' ').upper()}")
        self.cue_active = True
        self.set_status("Waiting", name)
        self.watchdog.start(FIRMWARE_TIMEOUT_MS + WATCHDOG_MARGIN_MS)
        self.update_enabled()

    # ---------- receiving ----------
    def on_ready_read(self):
        self.rx.extend(self.port.readAll().data())
        self.parse_packets()

    def parse_packets(self):
        while len(self.rx) >= 2:
            if self.rx[0] != START:
                self.log_line(f"RX stray byte {self.rx[0]:02X}")
                del self.rx[0]
                continue
            evt = self.rx[1]
            if evt == START:      # second start byte: resync on it
                del self.rx[0]
                continue
            del self.rx[:2]
            self.handle_event(evt)

    def handle_event(self, evt: int):
        self.log_line(f"RX event 0x{evt:02X}")
        if evt == EVT_DETECTED:
            self.end_cue("Detected")
        elif evt == EVT_TIMEOUT:
            self.end_cue("Timeout")
        else:
            self.log_line("Unknown event, ignored")

    def end_cue(self, status_key: str):
        self.reset_cue_state()
        self.set_status(status_key)
        self.update_enabled()

    def on_watchdog(self):
        self.log_line("Watchdog: no event received from the board")
        self.cue_active = False
        self.set_status("NoResponse", "event packet never arrived")
        self.update_enabled()


if __name__ == "__main__":
    app = QApplication(sys.argv)
    win = MainWindow()
    win.resize(560, 460)
    win.show()
    sys.exit(app.exec())