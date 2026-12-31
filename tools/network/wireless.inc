// SPDX-License-Identifier: MIT
// SANA-II wireless queries use storage owned by the caller's Exec pool.
// Association and keys stay with Pi4000. Scans are published by Wireless.
static int same(const UBYTE *a, const UBYTE *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}
struct Entry {
    struct TagItem tags[5];
    UBYTE name[33], mac[6];
};
static int wireless(NetReq *r, unsigned cmd) {
    int current = cmd != 0xc011;
    UBYTE selected[33];
    const UBYTE *match = 0;
    if (current) {
        if (REG(STATE) != 4)
            return 10;
        read_name(CURRENT, selected);
        match = selected;
    } else {
        struct TagItem *t = r->stats;
        for (int i = 0; t && i < 64 && t->ti_Tag; i++, t++) {
            if (t->ti_Tag == TAG_USER)
                match = (const UBYTE *)t->ti_Data;
        }
    }
    unsigned count = REG(AP_COUNT);
    if (count > 32)
        return 3;
    struct TagItem **list = 0;
    if (cmd == 0xc010) {
        if (!r->stats)
            return 3;
    } else {
        if (!r->data)
            return 3;
        if (!current) {
            list = AllocPooled(r->data, (count + 1) * sizeof *list);
            if (!list)
                return 1;
        }
        r->stats = list;
        r->len = 0;
    }
    for (unsigned i = 0; i < count; i++) {
        unsigned a = NETWORKS + i * STRIDE;
        UBYTE name[33];
        read_name(a, name);
        if (match && !same(match, name))
            continue;
        if (cmd == 0xc010) {
            LONG *quality = r->stats;
            quality[0] = REG(a + 32);
            quality[1] = 0;
            return 0;
        }
        struct Entry *e = AllocPooled(r->data, sizeof *e);
        if (!e)
            return 1;
        copy(e->name, name, 33);
        ULONG addr[2] = {REG(a + 40), REG(a + 44)};
        copy(e->mac, addr, 6);
        e->tags[0] = (struct TagItem){TAG_USER, (ULONG)e->name};
        e->tags[1] = (struct TagItem){TAG_USER + 1, (ULONG)e->mac};
        e->tags[2] = (struct TagItem){TAG_USER + 7, REG(a + 36)};
        e->tags[3] = (struct TagItem){TAG_USER + 8, REG(a + 32)};
        e->tags[4] = (struct TagItem){TAG_DONE, 0};
        if (current) {
            r->stats = e->tags;
            return 0;
        }
        list[r->len++] = e->tags;
    }
    return current ? 10 : 0;
}
