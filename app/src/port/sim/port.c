#include "board.h"

volatile uint32_t port_sim_gpio[3];

void port_sim_update(void)
{
    port_sim_gpio[2] = (port_sim_gpio[2] | port_sim_gpio[0]) & ~port_sim_gpio[1];
    port_sim_gpio[0] = 0;
    port_sim_gpio[1] = 0;
}
