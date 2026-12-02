"""Live plot of incoming bytes from a serial port.

Requires: pip install pyserial matplotlib
"""
from collections import deque

import matplotlib.pyplot as plt
import serial
from matplotlib.animation import FuncAnimation

PORT = "COM9"
BAUD = 115200
WINDOW = 500  # number of most recent bytes shown on the plot

data = deque([0] * WINDOW, maxlen=WINDOW)

ser = serial.Serial(PORT, BAUD, timeout=0)  # non-blocking reads

fig, ax = plt.subplots()
(line,) = ax.plot(range(WINDOW), list(data), lw=1)
ax.set_ylim(-5, 260)
ax.set_xlim(0, WINDOW - 1)
ax.set_xlabel("Sample")
ax.set_ylabel("Byte value (0-255)")
ax.set_title(f"{PORT} @ {BAUD} baud")
ax.grid(True, alpha=0.3)


def update(_frame):
    waiting = ser.in_waiting
    if waiting:
        data.extend(ser.read(waiting))  # bytes iterate as ints 0-255
        line.set_ydata(list(data))
    return (line,)


ani = FuncAnimation(fig, update, interval=30, blit=True, cache_frame_data=False)

try:
    plt.show()
finally:
    ser.close()