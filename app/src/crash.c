#include "crash.h"

#include <string.h>

#include <zephyr/arch/cpu.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/fatal.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>

#include "board.h"
#include "isa.h"
#include "runtime.h"

#define CRASH_MAGIC 0x43525348U

static PORT_RETAINED struct {
    uint32_t magic;
    atomic_t running; /* bits are table entries */
    uint32_t last; /* the one that began last */
    uint32_t fault;
    uint32_t pc;
    uint32_t cause;
    char names[RUNTIME_ENTRIES][FASM_MAX_NAME + 1];
} record;

static bool was_reset_by(uint32_t expected)
{
#ifdef CONFIG_HWINFO
    uint32_t cause = 0;

    return hwinfo_get_reset_cause(&cause) == 0 && (cause & expected) != 0;
#else
    ARG_UNUSED(expected);
    return false;
#endif
}

void crash_boot(struct crash_info *info)
{
    memset(info, 0, sizeof(*info));

    if (record.magic == CRASH_MAGIC) {
        if (record.fault != 0) {
            info->kind = CRASH_FAULT;
            info->pc = record.pc;
            info->cause = record.cause;
        }
        else if (was_reset_by(RESET_WATCHDOG)) { /* not by the user in the middle of a call */
            info->kind = CRASH_HANG;
        }
        if (info->kind != CRASH_NONE && record.last < RUNTIME_ENTRIES
            && (record.running & BIT(record.last)) != 0) {
            memcpy(info->name, record.names[record.last], sizeof(info->name) - 1);
        }
    }

    if (info->kind == CRASH_NONE && was_reset_by(RESET_BROWNOUT)) {
        info->kind = CRASH_BROWNOUT;
    }

    memset(&record, 0, sizeof(record));
    record.magic = CRASH_MAGIC;
}

void crash_set_name(size_t entry, const char *name)
{
    strncpy(record.names[entry], name, sizeof(record.names[entry]) - 1);
}

void crash_enter(size_t entry)
{
    record.last = entry;
    atomic_or(&record.running, (atomic_val_t)BIT(entry));
    compiler_barrier();
}

void crash_leave(size_t entry)
{
    compiler_barrier();
    atomic_and(&record.running, ~(atomic_val_t)BIT(entry));
}

/* Checked functions cannot fault, so a fault means a bug in the firmware: do not
 * try to continue, reboot without the functions instead.
 */
void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
    ARG_UNUSED(reason);

    record.fault = 1;
    isa_fault_info(esf, &record.pc, &record.cause);

    /* Output is buffered: send it all before it is lost */
    LOG_PANIC();
    k_busy_wait(100 * USEC_PER_MSEC);
    sys_reboot(SYS_REBOOT_COLD);
    CODE_UNREACHABLE;
}
