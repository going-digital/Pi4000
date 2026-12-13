Pi4000 - helpers for the Amiga

RTG-Setup  sets up Picasso96 for the graphics card uaegfx that is built
           into Pi4000: checks that Picasso96 is installed, puts aside
           WinUAE's uaegfx.card (it only works in WinUAE) and gives the
           monitor DEVS:Monitors/uaegfx the right tool type
           (BOARDTYPE=uaegfx). Then restart and pick a mode in
           Prefs/ScreenMode.

Picasso96 itself is not included; install it first (Aminet:
driver/video/Picasso96.lha, or Picasso96 from iComp).

This drive is amiga/hdd/Pi4000 on the SD card. If it is deleted, Pi4000
puts it back at the next start.
