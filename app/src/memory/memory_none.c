/* Instead of memory_list.c, without CONFIG_APP_MEMORY */
#include "memory_list.h"

#include <zephyr/sys/util.h>

void memory_list_load(void)
{
}

const struct memory *memory_list_get(size_t i)
{
    ARG_UNUSED(i);
    return NULL;
}
