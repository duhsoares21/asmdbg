"""Whether the display is on: Windows composes windows differently while it is dimmed or off, and
the images of a program's window then arrive one or two frames late (docs/timeflow/MEDICAO6.md),
so the tests that check which frame an image shows do not run."""
from __future__ import annotations

import ctypes
import sys
import time
import uuid

GUID_CONSOLE_DISPLAY_STATE = uuid.UUID("6fe69556-704a-47a0-8f24-c28d936fda47")
DEVICE_NOTIFY_CALLBACK = 2
DATA_OFFSET = 20                    # of Data in POWERBROADCAST_SETTING


def display_is_on() -> bool:
    if sys.platform != "win32":
        return False
    states: list[int] = []
    callback_type = ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p)

    @callback_type
    def changed(_context, _kind, setting):
        if setting:
            states.append(ctypes.string_at(setting + DATA_OFFSET, 1)[0])
        return 0

    class Subscription(ctypes.Structure):
        _fields_ = [("callback", callback_type), ("context", ctypes.c_void_p)]

    subscription = Subscription(changed, None)
    guid = (ctypes.c_byte * 16).from_buffer_copy(GUID_CONSOLE_DISPLAY_STATE.bytes_le)
    handle = ctypes.c_void_p()
    power = ctypes.WinDLL("powrprof")
    if power.PowerSettingRegisterNotification(guid, DEVICE_NOTIFY_CALLBACK, ctypes.byref(subscription),
                                              ctypes.byref(handle)) != 0:
        return True
    # Windows calls back with the current state, from another thread
    limit = time.monotonic() + 2
    while not states and time.monotonic() < limit:
        time.sleep(0.01)
    power.PowerSettingUnregisterNotification(handle)
    return not states or states[-1] == 1
