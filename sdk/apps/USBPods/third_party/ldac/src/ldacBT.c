/*
 * Copyright (C) 2013 - 2016 Sony Corporation
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "ldacBT.h"

#include "ldacBT_internal.c"
#include "ldacBT_api.c"

#ifdef CONFIG_NO_SDRAM_ENABLE
#include "ldac.h"

/* alloc_encode_ldac consumes two AC/ACSUB pairs and up to two blocks. */
#define ALIGNED_BYTES(type) ((sizeof(type) + 7u) & ~7u)
struct ldac_static_handle {
    STRUCT_LDACBT_HANDLE bt;
    HANDLE_LDAC_STRUCT core;
    unsigned char channels[2 * (ALIGNED_BYTES(AC) + ALIGNED_BYTES(ACSUB) +
                                ALIGNED_BYTES(AB))] __attribute__((aligned(8)));
};

HANDLE_LDAC_BT usbpods_ldac_setup_handle(void *memory, size_t capacity)
{
    struct ldac_static_handle *state = memory;
    if (capacity < sizeof(*state)) return NULL;
    memset(state, 0, sizeof(*state));
    state->core.sfinfo.p_mempos = (char *)state->channels;
    state->bt.hLDAC = &state->core;
    ldacBT_param_clear(&state->bt);
    return &state->bt;
}
#endif

