/*
 * ESP8266 FRC1 timer
 *
 * FRC1 is a 23-bit countdown timer. Writing LOAD rearms the timer and is
 * how the ESP8266 SDK schedules each software-PWM edge.
 */

#include "qemu/osdep.h"
#include "qemu/log.h"
#include "hw/irq.h"
#include "hw/xtensa/esp8266/esp8266_frc1.h"
#include "qemu/timer.h"
#include "system/simuliface.h"

#define FRC1_LOAD       0x00
#define FRC1_COUNT      0x04
#define FRC1_CTRL       0x08
#define FRC1_INT_CLEAR  0x0c
#define FRC2_LOAD       0x20
#define FRC2_COUNT      0x24
#define FRC2_CTRL       0x28
#define FRC2_INT        0x2c
#define FRC2_ALARM      0x30
#define FRC1_MASK       0x7fffff
/* FRC2 divider from FRC2_CTRL[3:2], same encoding as FRC1: 0 = APB/1,
 * 1 = APB/16, 2 and 3 = APB/256. The ESP-AT timer init writes 0x84 (APB/16). */
static uint32_t esp8266_frc2_prescaler(Esp8266Frc1State *s)
{
    switch ((s->frc2_ctrl >> 2) & 3) {
    case 0:
        return 1;
    case 1:
        return 16;
    default:
        return 256;
    }
}

/* Current FRC2 value without the LOAD offset (APB/prescaler ticks since t=0). */
static uint32_t esp8266_frc2_ticks(Esp8266Frc1State *s, uint64_t now)
{
    return (uint32_t)muldiv64(now, s->apb_freq,
                              NANOSECONDS_PER_SECOND * esp8266_frc2_prescaler(s));
}

static uint32_t esp8266_frc2_count(Esp8266Frc1State *s, uint64_t now)
{
    return esp8266_frc2_ticks(s, now) + s->frc2_offset;
}

static void esp8266_frc2_arm(Esp8266Frc1State *s)
{
    uint64_t now = getQemu_ns();

    timer_del(&s->frc2_timer);
    if (!s->frc2_alarm_armed) {
        return;
    }
    /* Equality match on a free-running up-counter: the alarm fires when the
     * count reaches the alarm value (a value already reached fires on the
     * next tick, after a full wrap-around). */
    uint32_t delta = s->frc2_alarm - esp8266_frc2_count(s, now);
    if (delta == 0) {
        delta = 1;
    }
    timer_mod(&s->frc2_timer,
              now + muldiv64((uint64_t)delta * esp8266_frc2_prescaler(s),
                             NANOSECONDS_PER_SECOND, s->apb_freq));
}

static void esp8266_frc2_cb(void *opaque)
{
    Esp8266Frc1State *s = ESP8266_FRC1(opaque);

    s->frc2_alarm_armed = false;
    s->frc2_int_pending = true;
    if (s->frc2_ctrl & BIT(0)) {
        qemu_irq_raise(s->irq2);      /* level */
    } else {
        qemu_irq_pulse(s->irq2);      /* edge */
    }
}

static uint64_t esp8266_frc1_ticks_to_ns(Esp8266Frc1State *s,
                                         uint32_t ticks)
{
    return muldiv64((uint64_t)ticks * s->prescaler, NANOSECONDS_PER_SECOND,
                    s->apb_freq);
}

static uint32_t esp8266_frc1_count(Esp8266Frc1State *s, uint64_t now)
{
    if (!s->enabled) {
        return s->count_base;
    }

    uint64_t elapsed = now - s->ns_base;
    uint64_t ticks = muldiv64(elapsed, s->apb_freq,
                              NANOSECONDS_PER_SECOND * s->prescaler);
    return ticks >= s->count_base ? 0 : s->count_base - ticks;
}

static void esp8266_frc1_arm(Esp8266Frc1State *s, uint32_t count)
{
    s->count_base = count & FRC1_MASK;
    s->ns_base = getQemu_ns();
    timer_del(&s->timer);
    if (s->enabled && s->count_base) {
        timer_mod(&s->timer,
                  s->ns_base + esp8266_frc1_ticks_to_ns(s, s->count_base));
    }
}

static void esp8266_frc1_cb(void *opaque)
{
    Esp8266Frc1State *s = ESP8266_FRC1(opaque);

    s->count_base = 0;
    s->ns_base = getQemu_ns();
    s->interrupt_pending = true;
    if (s->level_interrupt) {
        qemu_irq_raise(s->irq);
    } else {
        qemu_irq_pulse(s->irq);
    }

    if (s->autoreload) {
        esp8266_frc1_arm(s, s->load);
    }
}

static uint64_t esp8266_frc1_read(void *opaque, hwaddr addr,
                                  unsigned size)
{
    Esp8266Frc1State *s = ESP8266_FRC1(opaque);

    switch (addr) {
    case FRC1_LOAD:
        return s->load;
    case FRC1_COUNT:
        return esp8266_frc1_count(s,
                                  getQemu_ns());
    case FRC1_CTRL: {
        uint32_t divider = s->prescaler == 1 ? 0 :
                           s->prescaler == 16 ? 1 : 2;
        return (s->level_interrupt ? 1 : 0) | (divider << 2) |
               (s->autoreload ? (1u << 6) : 0) |
               (s->enabled ? (1u << 7) : 0);
    }
    case FRC2_LOAD:
        return 0;
    case FRC2_COUNT:
        /* FRC2 is the free-running clock used by the SDK timer queue
         * (NOW() in eagle_soc.h). It runs from APB_CLK/256. */
        return esp8266_frc2_count(s, getQemu_ns());
    case FRC2_CTRL:
        return s->frc2_ctrl;
    case FRC2_INT:
        return s->frc2_int_pending ? 1 : 0;
    case FRC2_ALARM:
        return s->frc2_alarm;
    case FRC1_INT_CLEAR:
    default:
        return 0;
    }
}

static void esp8266_frc1_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned size)
{
    Esp8266Frc1State *s = ESP8266_FRC1(opaque);

    switch (addr) {
    case FRC1_LOAD:
        s->load = value & FRC1_MASK;
        esp8266_frc1_arm(s, s->load);
        break;
    case FRC1_CTRL: {
        uint32_t count = esp8266_frc1_count(
            s, getQemu_ns());
        uint32_t divider = (value >> 2) & 3;
        s->prescaler = divider == 0 ? 1 : divider == 1 ? 16 : 256;
        s->level_interrupt = value & 1;
        s->autoreload = value & (1u << 6);
        s->enabled = value & (1u << 7);
        esp8266_frc1_arm(s, count ? count : s->load);
        break;
    }
    case FRC1_INT_CLEAR:
        s->interrupt_pending = false;
        qemu_irq_lower(s->irq);
        break;
    case FRC2_LOAD: {
        uint64_t now = getQemu_ns();
        s->frc2_offset = (uint32_t)value - esp8266_frc2_ticks(s, now);
        esp8266_frc2_arm(s);
        break;
    }
    case FRC2_CTRL: {
        /* Changing the divider must not jump the count: rebase the offset
         * against the new rate, then re-arm the alarm at the new rate. */
        uint64_t now = getQemu_ns();
        uint32_t count = esp8266_frc2_count(s, now);
        s->frc2_ctrl = value;
        s->frc2_offset = count - esp8266_frc2_ticks(s, now);
        esp8266_frc2_arm(s);
        break;
    }
    case FRC2_INT:
        s->frc2_int_pending = false;
        qemu_irq_lower(s->irq2);
        break;
    case FRC2_ALARM:
        s->frc2_alarm = value;
        s->frc2_alarm_armed = true;
        esp8266_frc2_arm(s);
        qemu_log_mask(LOG_ESP_IRQ, "esp8266-frc2: alarm=0x%08x ctrl=0x%02x\n",
                      s->frc2_alarm, s->frc2_ctrl);
        break;
    default:
        break;
    }
}

static const MemoryRegionOps esp8266_frc1_ops = {
    .read = esp8266_frc1_read,
    .write = esp8266_frc1_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

/* APB clock changed: keep the FRC1 count and the FRC2 count at the moment of
 * the change, then continue counting at the new rate. */
static void esp8266_frc_apb_changed(void *opaque, uint32_t apb_hz)
{
    Esp8266Frc1State *s = ESP8266_FRC1(opaque);
    uint64_t now = getQemu_ns();
    uint32_t frc1_count = esp8266_frc1_count(s, now);     /* old rate */
    uint32_t frc2_count = esp8266_frc2_count(s, now);     /* old rate */

    s->apb_freq = apb_hz;

    if (s->enabled && timer_pending(&s->timer)) {
        esp8266_frc1_arm(s, frc1_count ? frc1_count : 1);
    }

    s->frc2_offset = frc2_count - esp8266_frc2_ticks(s, now);
    esp8266_frc2_arm(s);
}

static void esp8266_frc1_reset(DeviceState *dev)
{
    Esp8266Frc1State *s = ESP8266_FRC1(dev);

    timer_del(&s->timer);
    qemu_irq_lower(s->irq);
    timer_del(&s->frc2_timer);
    qemu_irq_lower(s->irq2);
    s->frc2_offset = 0;
    s->frc2_ctrl = 0;
    s->frc2_alarm = 0;
    s->frc2_alarm_armed = false;
    s->frc2_int_pending = false;
    s->load = 0;
    s->count_base = 0;
    s->prescaler = 1;
    s->ns_base = getQemu_ns();
    s->enabled = false;
    s->autoreload = false;
    s->level_interrupt = false;
    s->interrupt_pending = false;
}

static void esp8266_frc1_init(Object *obj)
{
    Esp8266Frc1State *s = ESP8266_FRC1(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);

    memory_region_init_io(&s->iomem, obj, &esp8266_frc1_ops, s,
                          TYPE_ESP8266_FRC1, 0x34);
    sysbus_init_mmio(sbd, &s->iomem);
    sysbus_init_irq(sbd, &s->irq);
    sysbus_init_irq(sbd, &s->irq2);
    timer_init_ns(&s->timer, QEMU_CLOCK_VIRTUAL, esp8266_frc1_cb, s);
    timer_init_ns(&s->frc2_timer, QEMU_CLOCK_VIRTUAL, esp8266_frc2_cb, s);
    s->apb_freq = simuGetApbFreq();
    simuApbFreqRegister(esp8266_frc_apb_changed, s);
}

static void esp8266_frc1_finalize(Object *obj)
{
    Esp8266Frc1State *s = ESP8266_FRC1(obj);

    simuApbFreqUnregister(esp8266_frc_apb_changed, s);
}

static void esp8266_frc1_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    device_class_set_legacy_reset(dc, esp8266_frc1_reset);
}

static const TypeInfo esp8266_frc1_info = {
    .name = TYPE_ESP8266_FRC1,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Esp8266Frc1State),
    .instance_init = esp8266_frc1_init,
    .instance_finalize = esp8266_frc1_finalize,
    .class_init = esp8266_frc1_class_init,
};

static void esp8266_frc1_register_types(void)
{
    type_register_static(&esp8266_frc1_info);
}

type_init(esp8266_frc1_register_types)
