// SPDX-License-Identifier: MIT
#include "sana.h"
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/icon.h>
#include <dos/dosextens.h>
#include <workbench/workbench.h>

struct ExecBase *SysBase;
struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *IconBase;
static struct Window *win;
static UBYTE ssid[33], password[64];
static unsigned index_ap, used;
static int waiting, confirm;
static const char *message = "Select a network and type the password.";
static const char *states[] = {"Off", "Starting", "Ready", "Joining", "Connected", "Failed"};
static const char *labels[] = {"On", "Off", "Scan", "Next", "Use", "Save", "Forget"};
static void clear_key(void) {
    for (unsigned i = 0; i < 64; i++)
        ((volatile UBYTE *)password)[i] = 0;
    used = 0;
}
static void text(int x, int y, int ink, const char *s) {
    unsigned n = 0;
    while (s[n] && n < 55)
        n++;
    SetAPen(win->RPort, ink);
    Move(win->RPort, x, y);
    Text(win->RPort, (CONST_STRPTR)s, n);
}
static void box(int x, int y, int w, int h, int pen) {
    SetAPen(win->RPort, pen);
    RectFill(win->RPort, x, y, x + w - 1, y + h - 1);
}
static void select_ap(void) {
    if (index_ap >= REG(AP_COUNT))
        index_ap = 0;
    if (REG(AP_COUNT))
        read_name(NETWORKS + index_ap * STRIDE, ssid);
    else
        for (int i = 0; i < 33; i++)
            ssid[i] = 0;
    clear_key();
    confirm = 0;
}
static void draw(void) {
    unsigned state = REG(STATE);
    UBYTE active[33];
    read_name(CURRENT, active);
    box(5, 15, 451, 132, 0);
    text(12, 26, 1, "Wi-Fi");
    text(100, 26, 1, state < 6 ? states[state] : "Unknown");
    text(190, 26, 1, (char *)active);
    text(12, 44, 1, "Network");
    text(100, 44, 1, ssid[0] ? (char *)ssid : "Switch on Wi-Fi and scan");
    if (ssid[0] && (REG(NETWORKS + index_ap * STRIDE + 44) & 1))
        text(375, 44, 1, "Saved");
    text(12, 62, 1, "Password");
    char masked[40];
    unsigned n = used > 38 ? 38 : used;
    for (unsigned i = 0; i < n; i++)
        masked[i] = '*';
    masked[n] = 0;
    text(100, 62, 1, n ? masked : "(blank uses saved password)");
    for (int i = 0; i < 7; i++) {
        int x = 10 + i * 63;
        box(x, 74, 60, 17, 1);
        box(x + 1, 75, 58, 15, 2);
        text(x + 5, 85, 1, labels[i]);
    }
    text(12, 106, 1, message);
    text(12, 123, 1, "Use joins once. Save remembers after connection.");
    UBYTE notice[33];
    read_name(NOTICE, notice);
    text(12, 140, 1,
         notice[0] ? (char *)notice : "Saved keys on disk allow access to the network.");
}
static void action(unsigned b) {
    if (waiting)
        return;
    if (b != 6)
        confirm = 0;
    if (b == 3) {
        index_ap++;
        select_ap();
        message = "Type a password or reuse a saved one.";
        return;
    }
    if (b >= 4 && !ssid[0]) {
        message = "Scan and select a network first.";
        return;
    }
    if ((b == 4 || b == 5) && used && used < 8) {
        message = "Use 8 to 63 characters.";
        return;
    }
    if (b == 6 && !confirm) {
        confirm = 1;
        message = "Click Forget again to remove this profile.";
        return;
    }
    confirm = 0;
    if (b != 4 && b != 5)
        clear_key();
    waiting = submit(b < 3 ? b + 1 : b, ssid, password);
    clear_key();
    message = waiting ? "Request sent." : "Busy. Try again.";
}
static int same_name(UBYTE *a, UBYTE *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
static int window(void) {
    static struct NewWindow nw = {.LeftEdge = 8,
                                  .TopEdge = 14,
                                  .Width = 462,
                                  .Height = 152,
                                  .DetailPen = 0xff,
                                  .BlockPen = 0xff,
                                  .IDCMPFlags = IDCMP_CLOSEWINDOW | IDCMP_VANILLAKEY |
                                                IDCMP_MOUSEBUTTONS | IDCMP_INTUITICKS,
                                  .Flags = WFLG_DRAGBAR | WFLG_DEPTHGADGET | WFLG_CLOSEGADGET |
                                           WFLG_ACTIVATE | WFLG_SMART_REFRESH,
                                  .Title = (UBYTE *)"Wireless preferences",
                                  .Type = WBENCHSCREEN};
    win = OpenWindow(&nw);
    if (!win)
        return 20;
    static struct TextAttr topaz = {(STRPTR) "topaz.font", 8, 0, 0};
    struct TextFont *font = OpenFont(&topaz);
    if (font)
        SetFont(win->RPort, font);
    SetDrMd(win->RPort, JAM1);
    unsigned generation = REG(GENERATION);
    select_ap();
    draw();
    int done = 0;
    while (!done) {
        WaitPort(win->UserPort);
        struct IntuiMessage *m;
        while ((m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            unsigned cls = m->Class, key = m->Code;
            int x = m->MouseX, y = m->MouseY;
            ReplyMsg(&m->ExecMessage);
            if (cls == IDCMP_CLOSEWINDOW) {
                done = 1;
                break;
            }
            if (cls == IDCMP_INTUITICKS) {
                if (waiting && !REG(COMMAND)) {
                    waiting = 0;
                    message = REG(RESULT) ? "Request accepted. Check Wi-Fi status."
                                          : "Rejected. Check Wi-Fi and password.";
                } else if (generation == REG(GENERATION))
                    continue;
                generation = REG(GENERATION);
                UBYTE name[33];
                read_name(NETWORKS + index_ap * STRIDE, name);
                if (index_ap >= REG(AP_COUNT) || !ssid[0] || !same_name(name, ssid))
                    select_ap();
            } else if (cls == IDCMP_MOUSEBUTTONS && key == SELECTDOWN && x >= 10 && x < 451 &&
                       y >= 74 && y < 91)
                action((x - 10) / 63);
            else if (cls == IDCMP_VANILLAKEY) {
                confirm = 0;
                if (key == 27) {
                    done = 1;
                    break;
                }
                if (key == 8 && used)
                    password[--used] = 0;
                if (key >= 32 && key <= 126 && used < 63)
                    password[used++] = key;
                if (key == 13)
                    action(4);
            } else
                continue;
            draw();
        }
    }
    clear_key();
    CloseWindow(win);
    if (font)
        CloseFont(font);
    return 0;
}
int run(ULONG len, const char *args) {
    SysBase = *(struct ExecBase **)4;
    struct Process *p = (struct Process *)FindTask(0);
    struct Message *wb = 0;
    if (!p->pr_CLI) {
        WaitPort(&p->pr_MsgPort);
        wb = GetMsg(&p->pr_MsgPort);
    }
    int rc = 20;
    if (!wb && len >= 4 && args[0] == 'I' && args[1] == 'C' && args[2] == 'O' && args[3] == 'N') {
        IconBase = OpenLibrary((CONST_STRPTR) "icon.library", 37);
        if (IconBase) {
            struct DiskObject *icon = GetDefDiskObject(WBTOOL);
            if (icon) {
                if (PutDiskObject((STRPTR) "SYS:Prefs/Wireless", icon))
                    rc = 0;
                FreeDiskObject(icon);
            }
            CloseLibrary(IconBase);
        }
    } else if (REG(ID) == NIC_MAGIC) {
        IntuitionBase = (void *)OpenLibrary((CONST_STRPTR) "intuition.library", 37);
        GfxBase = (void *)OpenLibrary((CONST_STRPTR) "graphics.library", 37);
        if (IntuitionBase && GfxBase)
            rc = window();
        if (GfxBase)
            CloseLibrary((struct Library *)GfxBase);
        if (IntuitionBase)
            CloseLibrary((struct Library *)IntuitionBase);
    }
    if (wb) {
        Forbid();
        ReplyMsg(wb);
    }
    return rc;
}
