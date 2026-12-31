/* The node /agent of the devicetree: what the LLM may use, see dts/bindings/agent.yaml.
 *
 * Its child nodes are pins, I2C buses or sensors, which follows from the node that device points to: see devices.h.
 * AGENT_PINS(fn), AGENT_BUSES(fn) and AGENT_SENSORS(fn) expand fn(node) for each of a kind, and AGENT_ANALOG(fn) for
 * those sensors that are an ADC channel, for read_analog_mv in assembly.
 */
#ifndef AGENT_NODE_H
#define AGENT_NODE_H

#include <zephyr/devicetree.h>
#include <zephyr/sys/util_macro.h>

#define AGENT_NODE DT_PATH(agent)
#if DT_NODE_EXISTS(DT_PATH(agent_pins)) || DT_NODE_EXISTS(DT_PATH(agent_analog))                  \
    || DT_NODE_EXISTS(DT_PATH(agent_sensors)) || DT_NODE_EXISTS(DT_PATH(agent_i2c))
#error "agent-pins, agent-analog, agent-sensors and agent-i2c are now one node: agent, see docs/devicetree.md"
#endif
#if !DT_NODE_HAS_COMPAT(AGENT_NODE, agent)
#error "The devicetree overlay of this board has no node agent with compatible = \"agent\""
#endif

#define AGENT_DEVICE(node) DT_PHANDLE(node, device)
/* water-pump becomes water_pump, because of the names in assembly */
#define AGENT_TOKEN(node)  DT_NODE_FULL_NAME_TOKEN(node)
#define AGENT_NAME(node)   STRINGIFY(AGENT_TOKEN(node))

/* 1 or 0 */
#define AGENT_IS_ANALOG(node) DT_NODE_HAS_PROP(AGENT_DEVICE(node), io_channels)
#define AGENT_IS_PIN(node)                                                                        \
    UTIL_OR(DT_NODE_HAS_COMPAT(DT_PARENT(AGENT_DEVICE(node)), gpio_leds), AGENT_IS_INPUT_PIN(node))
#define AGENT_IS_INPUT_PIN(node) DT_NODE_HAS_COMPAT(DT_PARENT(AGENT_DEVICE(node)), gpio_keys)

/* Zephyr has no macro for this. Every I2C controller has this property, because it has a default in i2c-controller.yaml,
 * and nothing else has it.
 */
#define AGENT_IS_BUS(node) DT_NODE_HAS_PROP(AGENT_DEVICE(node), sq_size)

#define AGENT_IF_PIN(node, fn)    COND_CODE_1(AGENT_IS_PIN(node), (fn(node)), ())
#define AGENT_IF_ANALOG(node, fn) COND_CODE_1(AGENT_IS_ANALOG(node), (fn(node)), ())
#define AGENT_IF_BUS(node, fn)    COND_CODE_1(AGENT_IS_BUS(node), (fn(node)), ())
#define AGENT_IF_SENSOR(node, fn) COND_CODE_1(UTIL_OR(AGENT_IS_PIN(node), AGENT_IS_BUS(node)), (), (fn(node)))
#define AGENT_PINS(fn)    DT_FOREACH_CHILD_STATUS_OKAY_VARGS(AGENT_NODE, AGENT_IF_PIN, fn)
#define AGENT_BUSES(fn)   DT_FOREACH_CHILD_STATUS_OKAY_VARGS(AGENT_NODE, AGENT_IF_BUS, fn)
#define AGENT_SENSORS(fn) DT_FOREACH_CHILD_STATUS_OKAY_VARGS(AGENT_NODE, AGENT_IF_SENSOR, fn)
#define AGENT_ANALOG(fn)  DT_FOREACH_CHILD_STATUS_OKAY_VARGS(AGENT_NODE, AGENT_IF_ANALOG, fn)

/* Also for #if */
#define AGENT_PLUS_ONE(node) +1
#define AGENT_NUM_PINS    (0 AGENT_PINS(AGENT_PLUS_ONE))
#define AGENT_NUM_BUSES   (0 AGENT_BUSES(AGENT_PLUS_ONE))
#define AGENT_NUM_SENSORS (0 AGENT_SENSORS(AGENT_PLUS_ONE))
#define AGENT_NUM_ANALOG  (0 AGENT_ANALOG(AGENT_PLUS_ONE))

#endif
