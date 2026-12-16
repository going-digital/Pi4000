#!/usr/bin/env bash
# The SMB server with lwIP and the real FAT/exFAT driver on a card image, tried
# with smbclient and with the Explorer's way of copying (wintest.py).
# Needs root (TAP device), smbclient, mkfs.exfat, parted, python3 + smbprotocol.
# usage: run.sh [exfat|fat] [cluster: 32K, 128K ... / sectors for fat]
set -eu
cd "$(dirname "$0")"
FS=${1:-exfat}; CL=${2:-32K}; [ "$FS" = fat ] && CL=${2:-8}
T=$(mktemp -d); trap 'pkill -x smbsrv 2>/dev/null; rm -rf "$T"' EXIT
L=../../../machine/arm/ext/lwip/src; A=../../../machine/arm
mkdir -p "$T/inc/arch"
cp ../stub/support.h ../stub/tlsf.h "$T/inc/" 2>/dev/null || true
printf '#include <stdio.h>\n#include <stdlib.h>\n#define tlsf 0\n#define tlsf_malloc(t,n) malloc(n)\n#define tlsf_free(t,p) free(p)\n' > "$T/inc/tlsf.h"
printf '#include <stdio.h>\n#include <stdlib.h>\n' > "$T/inc/support.h"
cp $A/ext/lwip/port/lwipopts.h "$T/inc/"
cat > "$T/inc/arch/cc.h" <<'EOF'
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define LWIP_PLATFORM_DIAG(x) do { printf x; } while (0)
#define LWIP_PLATFORM_ASSERT(x) do { printf("ASSERT %s %s:%d\n", x, __FILE__, __LINE__); abort(); } while (0)
#define LWIP_RAND() ((u32_t)rand())
EOF
gcc -O1 -g -w -DBM_FAT_HOST_TEST -I"$T/inc" -I$L/include -I$A -o "$T/smbsrv" smbsrv.c $A/bm_fat.c $A/bm_netsvc.c $A/bm_smb.c \
    $A/bm_crypto.c $L/core/*.c $L/core/ipv4/*.c $L/netif/ethernet.c
IMG="$T/sd.img"; truncate -s 4G "$IMG"
parted -s "$IMG" mklabel msdos mkpart primary fat32 1MiB 100% 2>/dev/null
if [ "$FS" = exfat ]; then
  printf '\x07' | dd of="$IMG" bs=1 seek=450 conv=notrunc status=none
  truncate -s 4095M "$T/p.img"; mkfs.exfat -q -c "$CL" "$T/p.img" >/dev/null
  dd if="$T/p.img" of="$IMG" bs=1M seek=1 conv=notrunc,sparse status=none
else
  mkfs.fat -F 32 -S 512 -s "$CL" --offset 2048 "$IMG" >/dev/null
fi
head -c 5000000 /dev/urandom > "$T/big.bin"; head -c 1500000 /dev/urandom > "$T/mid.bin"
start() { pkill -x smbsrv 2>/dev/null || true; sleep 0.3; (cd "$T" && SMBLOG="$T/smb.log" ./smbsrv "$1" "$2" sd.img >/dev/null 2>&1 &); for i in $(seq 1 30); do grep -q "SMB on port" "$T/smb.log" 2>/dev/null && break; sleep 0.5; done; sleep 0.3; }
echo "== $FS, clusters $CL"
start 0 0
python3 wintest.py | tail -10
python3 drop.py w; sleep 0.5; python3 drop.py r
for cond in "0 0" "2000 0" "3000 20"; do
  start $cond; rm -f "$T/b.bin" "$T/m.bin"
  (cd "$T" && timeout 300 smbclient //10.77.0.2/amiga -U user%amiga -m SMB2 -t 60 \
      -c 'cd adf; put mid.bin; put big.bin; get big.bin b.bin; get mid.bin m.bin' >/dev/null 2>&1) || true
  cmp -s "$T/big.bin" "$T/b.bin" && cmp -s "$T/mid.bin" "$T/m.bin" && echo "smbclient, card $cond: ok" || echo "smbclient, card $cond: FAIL"
done
pkill -x smbsrv; sleep 0.3
dd if="$IMG" of="$T/p.img" bs=1M skip=1 status=none conv=sparse
if [ "$FS" = exfat ]; then fsck.exfat -n "$T/p.img" 2>&1 | tail -1; else fsck.fat -n "$T/p.img" 2>&1 | tail -1; fi
