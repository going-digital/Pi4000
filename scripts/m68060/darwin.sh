# SPDX-License-Identifier: MPL-2.0
sed 's/^uint32_t EMIT_CAS2(.*alias.*/#define EMIT_CAS2 EMIT_CAS/' "$src/M68k_LINE0.c" > "$out/line0.c"
sed -E 's/^static uint32_t ([a-zA-Z0-9_]+)\(.*alias\("([^"]+)"\).*/#define \1 \2/' "$src/M68k_LINEE.c" > "$out/linee.c"
sed '/__attribute__((alias/d' "$src/M68k_MULDIV.c" > "$out/muldiv.c"
sed 's/:"+w"(x):"0"(x)/:"+w"(x)/' "$src/math/libm.h" > "$out/math/libm.h"
sed '/^void .*__trampoline_icache_invalidate(void)/,/^}/d' "$src/M68k_LINEF.c" > "$out/linef.c"
# Use the same immediate encoder without linking the kernel's libc.
sed -n '/^uint32_t number_to_mask(/,$p' "$src/support.c" > "$out/immediate.inc"
sed '/^int M68K_GetINSNLength(/,$d' "$src/M68k_SR.c" > "$out/length.c"
