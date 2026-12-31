#!/bin/bash
# SPDX-License-Identifier: MIT
set -euo pipefail
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 -B scripts/check-cm5-wlan.py
a=machine/arm
l=$a/ext/lwip/src
mkdir "$tmp/arch"
cp "$a/ext/lwip/port/lwipopts.h" "$tmp/"
cat >"$tmp/arch/cc.h" <<'HEADER'
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#undef htons
#undef ntohs
#undef htonl
#undef ntohl
#define LWIP_PLATFORM_DIAG(x) do { printf x; } while (0)
#define LWIP_PLATFORM_ASSERT(x) do { fprintf(stderr,"%s\n",x); abort(); } while (0)
#define LWIP_RAND() ((u32_t)rand())
HEADER
touch "$tmp/support.h"
cat >"$tmp/tlsf.h" <<'HEADER'
#define tlsf 0
#define tlsf_malloc(t,n) malloc(n)
#define tlsf_free(t,p) free(p)
HEADER
link=(-Wl,-dead_strip)
if [[ $(uname) != Darwin ]]; then link=(-Wl,--gc-sections); fi
cc -O2 -ffunction-sections -fdata-sections "${link[@]}" -DBM_NET_HOST_TEST -DCM5_WIFI \
    -I"$tmp" -I"$a" -I"$l/include" tests/cm5_dhcp.c "$a/cm5_guest.c" "$l"/core/*.c "$l"/core/ipv4/*.c \
    "$l"/netif/ethernet.c "$l"/apps/mdns/*.c -o "$tmp/dhcp"
"$tmp/dhcp"
python3 -B tests/test_cm5_network.py
cc -std=c11 -Wall -Wextra -Werror -O2 tests/cm5_guest.c -o "$tmp/guest"
"$tmp/guest"
cc -std=c11 -O2 -I"$a" tests/cm5_provision.c "$a/bm_crypto.c" -o "$tmp/provision"
python3 -B - <<'PY' | "$tmp/provision"
import sys
from tools.lab.provision import record
from tools.lab.install_profile import profile
sys.stdout.buffer.write(record(1)+record(2,b'Test AP',bytes(range(1,33)),bytes([42])*32)+record(3))
sys.stdout.buffer.write(profile(b"Test AP", b"testpass"))
PY
cc -std=c11 -Wall -Wextra -Werror tests/cm5_watch.c -o "$tmp/watch"
"$tmp/watch"
python3 -B tools/lab/test_protocol.py
