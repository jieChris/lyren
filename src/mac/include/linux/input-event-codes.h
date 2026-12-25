#pragma once
// macOS stand-in for the Linux evdev header: the shared UI code names pointer buttons by their evdev codes,
// and the Cocoa backend reports NSEvent buttons with the same values.
#define BTN_LEFT 0x110
#define BTN_RIGHT 0x111
#define BTN_MIDDLE 0x112
#define BTN_SIDE 0x113
#define BTN_EXTRA 0x114
