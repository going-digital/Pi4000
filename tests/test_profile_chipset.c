/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "aga/chipset.h"
#include "aga/regs.h"
#include "../machine/core/src/internal.h"

int main(void)
{
    uint8_t *ram = calloc(1, 2u<<20);
    aga_config_t config = {0};
    aga_t *a = aga_create(ram,2u<<20,&config);
    assert(a && ram);
    assert(aga_custom_rget(a,DENISEID) == DENISEID_LISA);
    aga_set_ecs_forced(a,1);
    aga_reset(a);
    assert(aga_custom_rget(a,DENISEID) == 0xfc);
    assert((aga_custom_rget(a,VPOSR) & 0x2000) != 0);
    aga_custom_wput(a,DIWHIGH,0x0101);
    assert(a->regs[DIWHIGH/2]==0x0101);
    aga_custom_wput(a,FMODE,3);
    assert(!a->regs[FMODE/2]);
    aga_set_ocs(a);
    aga_reset(a);
    assert(aga_custom_rget(a,DENISEID) == 0xffff);
    assert(!(aga_custom_rget(a,VPOSR) & 0x2000));
    aga_custom_wput(a,DIWHIGH,0x0101);
    assert(!a->regs[DIWHIGH/2]);
    aga_custom_wput(a,BLTSIZV,8);
    assert(!a->regs[BLTSIZV/2]);
    aga_set_ecs(a,0);
    aga_custom_wput(a,FMODE,3);
    assert(a->regs[FMODE/2]==3);
    assert(aga_custom_rget(a,DENISEID) == DENISEID_LISA);
    aga_destroy(a);
    free(ram);
    puts("AGA, ECS and OCS identity and reset checks passed");
}
