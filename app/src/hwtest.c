/* ESP32-C3 hardware test (just board-test hwtest).
 *
 * Runs the automatic checks, then loops: blinks the LED, prints the chip
 * temperature and reports BOOT button presses. A BOOT press also reruns the
 * checks, so nothing is lost if the monitor was opened late.
 */

#include <errno.h>
#include <string.h>

#include <zephyr/app_version.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/device.h>
#include <zephyr/drivers/entropy.h>
#include <zephyr/drivers/flash.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include "hwtest.h"

#include <hal/efuse_hal.h>
#include <soc/soc.h>

#define RAM_TEST_WORDS    4096
#define ESP_IMAGE_MAGIC   0xE9
#define RAM_EXEC_ROUNDS   1000

/* RV32I machine code */
#define INSN_ADDI_A0_A0(imm) (((uint32_t)(imm) << 20) | 0x00050513U)
#define INSN_SLLI_A0_A0_1    0x00151513U
#define INSN_RET             0x00008067U
#define BLE_SCAN_TIME     K_SECONDS(5)
#define POLL_MS           20
#define STATUS_MS         2000

static const struct gpio_dt_spec led = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static const struct gpio_dt_spec button = GPIO_DT_SPEC_GET(DT_ALIAS(sw0), gpios);
static const struct device *const temp_dev = DEVICE_DT_GET(DT_NODELABEL(coretemp));
static const struct device *const entropy_dev = DEVICE_DT_GET(DT_CHOSEN(zephyr_entropy));

static volatile uint32_t ram_buf[RAM_TEST_WORDS];

static atomic_t adv_count;
static atomic_t best_rssi;

static int passed;
static int failed;

static void report(const char *name, bool ok)
{
    printk("[%s] %s\n", ok ? "PASS" : "FAIL", name);
    if (ok) {
        passed++;
    } else {
        failed++;
    }
}

static void print_chip_info(void)
{
    uint8_t mac[6];
    uint32_t cause = 0;
    unsigned int rev = efuse_hal_chip_revision();

    printk("Board       : %s\n", CONFIG_BOARD_TARGET);
    printk("Chip rev    : v%u.%u\n", rev / 100, rev % 100);

    if (hwinfo_get_device_id(mac, sizeof(mac)) == sizeof(mac)) {
        printk("MAC         : %02X:%02X:%02X:%02X:%02X:%02X\n", mac[0], mac[1], mac[2],
               mac[3], mac[4], mac[5]);
    }

    if (hwinfo_get_reset_cause(&cause) == 0) {
        printk("Reset cause : 0x%x%s%s%s%s%s\n", cause, (cause & RESET_POR) ? " power-on" : "",
               (cause & RESET_PIN) ? " pin" : "", (cause & RESET_SOFTWARE) ? " software" : "",
               (cause & RESET_WATCHDOG) ? " watchdog" : "",
               (cause & RESET_BROWNOUT) ? " BROWNOUT (check power supply)" : "");
    }
}

static bool test_ram(void)
{
    static const uint32_t patterns[] = {0x00000000, 0xFFFFFFFF, 0xAAAAAAAA, 0x55555555};

    for (size_t p = 0; p < ARRAY_SIZE(patterns); p++) {
        /* XOR with the index so that address-line faults show up too */
        for (uint32_t i = 0; i < RAM_TEST_WORDS; i++) {
            ram_buf[i] = patterns[p] ^ i;
        }
        for (uint32_t i = 0; i < RAM_TEST_WORDS; i++) {
            if (ram_buf[i] != (patterns[p] ^ i)) {
                printk("  mismatch at word %u\n", i);
                return false;
            }
        }
    }

    return true;
}

/* Read-only: the firmware is flashed at address 0 (no MCUboot) and must start with
 * the ESP image magic byte.
 */
static bool test_flash(void)
{
    const struct device *flash = DEVICE_DT_GET(DT_CHOSEN(zephyr_flash_controller));
    uint8_t magic = 0;
    int ret = device_is_ready(flash) ? flash_read(flash, 0, &magic, sizeof(magic)) : -ENODEV;

    printk("  ret=%d first byte=0x%02x\n", ret, magic);
    return ret == 0 && magic == ESP_IMAGE_MAGIC;
}

static bool test_rng(void)
{
    uint8_t a[16];
    uint8_t b[16];

    if (!device_is_ready(entropy_dev) || entropy_get_entropy(entropy_dev, a, sizeof(a)) != 0 ||
        entropy_get_entropy(entropy_dev, b, sizeof(b)) != 0) {
        return false;
    }

    return memcmp(a, b, sizeof(a)) != 0;
}

static int read_temp(struct sensor_value *val)
{
    int ret;

    if (!device_is_ready(temp_dev)) {
        return -ENODEV;
    }

    ret = sensor_sample_fetch(temp_dev);
    return ret ? ret : sensor_channel_get(temp_dev, SENSOR_CHAN_DIE_TEMP, val);
}

static bool test_temp(void)
{
    struct sensor_value val;

    if (read_temp(&val) != 0) {
        return false;
    }

    printk("  die temperature: %d C\n", val.val1);
    return val.val1 > -20 && val.val1 < 100;
}

/* The Bluetooth host normally gets bt_rand() from its crypto code, which needs
 * the mbedtls module. That is disabled in prj.conf, so provide it from the
 * hardware RNG. Remove this if CONFIG_BT_HOST_CRYPTO is enabled.
 */
int bt_rand(void *buf, size_t len);

int bt_rand(void *buf, size_t len)
{
    return entropy_get_entropy(entropy_dev, buf, len);
}

static void ble_adv_received(const bt_addr_le_t *addr, int8_t rssi, uint8_t type,
                             struct net_buf_simple *buf)
{
    ARG_UNUSED(addr);
    ARG_UNUSED(type);
    ARG_UNUSED(buf);

    atomic_inc(&adv_count);
    if (rssi > atomic_get(&best_rssi)) {
        atomic_set(&best_rssi, rssi);
    }
}

/* Needs at least one BLE device (phone, earbuds, ...) advertising nearby. */
static bool test_ble(void)
{
    int ret;

    if (!bt_is_ready()) {
        ret = bt_enable(NULL);
        if (ret != 0) {
            printk("  Bluetooth init failed: %d\n", ret);
            return false;
        }
    }

    atomic_clear(&adv_count);
    atomic_set(&best_rssi, INT8_MIN);

    ret = bt_le_scan_start(BT_LE_SCAN_PASSIVE, ble_adv_received);
    if (ret != 0) {
        printk("  scan start failed: %d\n", ret);
        return false;
    }
    k_sleep(BLE_SCAN_TIME);
    bt_le_scan_stop();

    if (atomic_get(&adv_count) == 0) {
        printk("  radio started, but no BLE advertisements were received\n");
        return false;
    }

    printk("  %ld advertisements, strongest %ld dBm\n", (long)atomic_get(&adv_count),
           (long)atomic_get(&best_rssi));
    return true;
}

typedef int32_t (*ram_fn_t)(int32_t x);

/* volatile: every store must reach RAM before the code is executed */
static volatile uint32_t code_slot[2] __aligned(16);

/* Write "insn; ret" through the data bus address, then call it through the
 * instruction bus address of the same SRAM.
 */
static int32_t ram_exec(uint32_t insn, int32_t x)
{
    ram_fn_t fn = (ram_fn_t)MAP_DRAM_TO_IRAM((uintptr_t)code_slot);

    code_slot[0] = insn;
    code_slot[1] = INSN_RET;
    __asm__ volatile("fence.i" ::: "memory");

    return fn(x);
}

static bool test_ram_exec(void)
{
    int32_t got;

    printk("  write at 0x%08lx, execute at 0x%08lx\n", (unsigned long)(uintptr_t)code_slot,
           (unsigned long)MAP_DRAM_TO_IRAM((uintptr_t)code_slot));

    got = ram_exec(INSN_ADDI_A0_A0(1), 1);
    printk("  addi: f(1) = %d, expected 2\n", got);
    if (got != 2) {
        return false;
    }

    got = ram_exec(INSN_SLLI_A0_A0_1, 21);
    printk("  slli: f(21) = %d, expected 42\n", got);
    if (got != 42) {
        return false;
    }

    /* Rewrite the same slot repeatedly to catch stale instruction fetches */
    for (int32_t i = 1; i <= RAM_EXEC_ROUNDS; i++) {
        got = ram_exec(INSN_ADDI_A0_A0(i), 0);
        if (got != i) {
            printk("  rewrite %d returned %d\n", i, got);
            return false;
        }
    }
    printk("  %d rewrites OK\n", RAM_EXEC_ROUNDS);

    return true;
}

static void run_tests(void)
{
    passed = 0;
    failed = 0;

    printk("\n===== ESP32-C3 hardware test v%s =====\n", APP_VERSION_STRING);
    print_chip_info();
    printk("\n");

    report("RAM pattern (16 KB)", test_ram());
    report("Flash read", test_flash());
    report("Random generator", test_rng());
    report("Temperature sensor", test_temp());
    report("BLE scan (radio/antenna)", test_ble());
    /* Last: a fault here stops the system */
    report("RAM exec", test_ram_exec());

    printk("\n===== %d passed, %d failed =====\n", passed, failed);
    printk("Manual checks: the LED on GPIO%u should blink; press BOOT (GPIO%u) to rerun.\n\n",
           led.pin, button.pin);
}

void hwtest_run(void)
{
    bool button_ok = gpio_is_ready_dt(&button) &&
                     gpio_pin_configure_dt(&button, GPIO_INPUT) == 0;
    bool led_ok = gpio_is_ready_dt(&led) &&
                  gpio_pin_configure_dt(&led, GPIO_OUTPUT_INACTIVE) == 0;
    bool was_pressed = false;
    int64_t next_status = 0;

    /* Give the USB port time to re-enumerate and the monitor time to attach */
    k_sleep(K_SECONDS(3));

    if (!button_ok || !led_ok) {
        printk("GPIO setup failed (button %d, LED %d)\n", button_ok, led_ok);
    }

    run_tests();

    while (1) {
        bool pressed = button_ok && gpio_pin_get_dt(&button) == 1;

        if (pressed && !was_pressed) {
            printk("BOOT button pressed\n");
            run_tests();
        }
        was_pressed = pressed;

        if (k_uptime_get() >= next_status) {
            struct sensor_value val = {0};
            int ret = read_temp(&val);

            next_status = k_uptime_get() + STATUS_MS;
            printk("uptime %lld s, temp %d C%s, last result: %d passed, %d failed\n",
                   k_uptime_get() / 1000, val.val1, ret ? " (read error)" : "", passed, failed);
        }

        if (led_ok) {
            /* 1 Hz blink */
            gpio_pin_set_dt(&led, (k_uptime_get() / 500) % 2);
        }

        k_msleep(POLL_MS);
    }
}
