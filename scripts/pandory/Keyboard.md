# THEA1200 keyboard on Linux

[The 97-key map](THEA1200-HID.csv) records the physical labels, HID keyboard
page usages, Linux events and Amiga make codes. The break code adds bit 7.
The original trial labels are retained separately. In particular, the trial
called Pound was the @/# key between semicolon and the ISO key by Return.

All 97 single-key trials have a matching MSC_SCAN and a complete eight-byte
press and release on the first USB interface (1c59:fe01, event2 and hidraw2
in these captures). Byte 0 contains modifier bits, byte 1 is reserved and
bytes 2 through 7 contain usage slots. This survey does not establish
multi-key rollover. The sibling consumer interface advertised Home capability
but provided no key events in the first HOME trial. A repeat on the typing
interface established both make and break for HOME and HELP.

| Position | HID | Linux | Destination |
|---|---|---|---|
| HOME | 4A | KEY_HOME | Return to Pandory on release |
| HELP | 4E | KEY_PAGEDOWN | 5F |
| Backslash left of Backspace | 44 | KEY_F11 | 0D |
| ISO by Return | 32 | KEY_BACKSLASH | 2B |
| ISO by left Shift | 64 | KEY_102ND | 30 |
| @/# | 34 | KEY_APOSTROPHE | 2A |
| Keypad parentheses | 69, 6A | KEY_F14, KEY_F15 | 5A, 5B |
| Filled and outline Amiga | E3, E7 | KEY_LEFTMETA, KEY_RIGHTMETA | 66, 67 |

The normal Pandory live launcher sets M68060_KBD to auto by default. Device
matching requires USB, the measured vendor and product IDs, KEY_A and
KEY_PAGEDOWN. An explicit event path remains available. The Linux frontend
has no settings overlay. HOME is a host command and ends the live session.
EVIOCGRAB keeps guest shortcuts out of the terminal while the emulator runs.
The grab ends when the descriptor closes. A failed grab stops launch.
The separate EmuLab live test still requires explicit keyboard selection.

The Linux build checks the recorded reports in keyboard-fixtures.py. Its
io-test replays the Linux codes through the frontend, checks make, repeat
suppression, break and queue order, and checks that HOME stays out of the
guest. Physical discovery and exclusive access need a live test on THEA1200.
