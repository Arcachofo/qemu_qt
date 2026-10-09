#include "qemu/osdep.h"
#include "hw/sysbus.h"
#include "qemu/log.h"
#include "qapi/error.h"
#include "hw/xtensa/esp32/esp32_ledc.h"

#include "system/simuliface.h"
#include "hw/xtensa/esp32/esp32.h"

#define ESP32_LEDC_REGS_SIZE (A_LEDC_CONF_REG + 4)
/* Bridge payload: frequency [0:26], resolution [27:31], update [32], reset [33], pause [34]. */
#define LEDC_TIMER_BRIDGE_FREQ_BITS 27
#define LEDC_TIMER_BRIDGE_FREQ_MASK ((1U << LEDC_TIMER_BRIDGE_FREQ_BITS) - 1)
#define LEDC_TIMER_BRIDGE_RES_SHIFT LEDC_TIMER_BRIDGE_FREQ_BITS
#define LEDC_TIMER_BRIDGE_UPDATE_SHIFT 32
#define LEDC_TIMER_BRIDGE_RESET_SHIFT 33
#define LEDC_TIMER_BRIDGE_PAUSE_SHIFT 34

static uint64_t esp32_ledc_pack_timer(uint32_t freq, uint32_t duty_res,
                                     bool update, bool reset, bool pause)
{
    if (freq > LEDC_TIMER_BRIDGE_FREQ_MASK) {
        freq = LEDC_TIMER_BRIDGE_FREQ_MASK;
    }
    return ((uint64_t)(duty_res & 0x1f) << LEDC_TIMER_BRIDGE_RES_SHIFT) |
           freq |
           ((uint64_t)update << LEDC_TIMER_BRIDGE_UPDATE_SHIFT) |
           ((uint64_t)reset << LEDC_TIMER_BRIDGE_RESET_SHIFT) |
           ((uint64_t)pause << LEDC_TIMER_BRIDGE_PAUSE_SHIFT);
}

static uint64_t esp32_ledc_read(void *opaque, hwaddr addr, unsigned int size)
{
    Esp32LEDCState *s = ESP32_LEDC(opaque);
    uint64_t r = 0;
    switch (addr) {
    case A_LEDC_HSTIMER0_CONF_REG:
    case A_LEDC_HSTIMER1_CONF_REG:
    case A_LEDC_HSTIMER2_CONF_REG:
    case A_LEDC_HSTIMER3_CONF_REG:
    case A_LEDC_LSTIMER0_CONF_REG:
    case A_LEDC_LSTIMER1_CONF_REG:
    case A_LEDC_LSTIMER2_CONF_REG:
    case A_LEDC_LSTIMER3_CONF_REG:
        r = s->timer_conf_reg[(addr - A_LEDC_HSTIMER0_CONF_REG) / 0x8];
        break;

    case A_LEDC_HSTIMER0_VALUE_REG:
    case A_LEDC_HSTIMER1_VALUE_REG:
    case A_LEDC_HSTIMER2_VALUE_REG:
    case A_LEDC_HSTIMER3_VALUE_REG:
    case A_LEDC_LSTIMER0_VALUE_REG:
    case A_LEDC_LSTIMER1_VALUE_REG:
    case A_LEDC_LSTIMER2_VALUE_REG:
    case A_LEDC_LSTIMER3_VALUE_REG:
        r = readReg((s->iomem.addr & 0x000FFFFF) + addr);
        break;

    case A_LEDC_HSCH0_CONF0_REG:
    case A_LEDC_HSCH1_CONF0_REG:
    case A_LEDC_HSCH2_CONF0_REG:
    case A_LEDC_HSCH3_CONF0_REG:
    case A_LEDC_HSCH4_CONF0_REG:
    case A_LEDC_HSCH5_CONF0_REG:
    case A_LEDC_HSCH6_CONF0_REG:
    case A_LEDC_HSCH7_CONF0_REG:
    case A_LEDC_LSCH0_CONF0_REG:
    case A_LEDC_LSCH1_CONF0_REG:
    case A_LEDC_LSCH2_CONF0_REG:
    case A_LEDC_LSCH3_CONF0_REG:
    case A_LEDC_LSCH4_CONF0_REG:
    case A_LEDC_LSCH5_CONF0_REG:
    case A_LEDC_LSCH6_CONF0_REG:
    case A_LEDC_LSCH7_CONF0_REG:
        r = s->channel_conf0_reg[(addr - A_LEDC_HSCH0_CONF0_REG) / 0x14];
        break;
    }
    return r;
}

static uint32_t esp32_ledc_get_permille(Esp32LEDCState *s, uint32_t value, hwaddr addr)
{
    uint32_t duty_val = (value >> 4) & ((1 << 21) - 1);
    uint32_t duty_res;
    if (((addr - A_LEDC_HSCH0_DUTY_REG) / 0x14) < 8) {
        /* get duty res for the high speed channel from high speed timer */
        duty_res = s->duty_res[(s->channel_conf0_reg[(addr - A_LEDC_HSCH0_DUTY_REG) / 0x14] & ((1 << 2) - 1))];
    } else {
        /* get duty res for the low speed channel from low speed timer */
        duty_res = s->duty_res[((s->channel_conf0_reg[(addr - A_LEDC_HSCH0_DUTY_REG) / 0x14]) & ((1 << 2) - 1)) + 4];
    }
    if (!duty_res || duty_res > 20) return 0;

    uint32_t max_duty = 1U << duty_res;
    if (duty_val > max_duty) duty_val = max_duty;
    return (uint32_t)(1000ULL * duty_val / max_duty);
}

static void esp32_ledc_write(void *opaque, hwaddr addr, uint64_t value, unsigned int size)
{
    Esp32LEDCState *s = ESP32_LEDC(opaque);
    switch (addr) {
    case A_LEDC_CONF_REG:
        s->conf_reg = value & 1;
        break;
    case A_LEDC_HSTIMER0_CONF_REG:
    case A_LEDC_HSTIMER1_CONF_REG:
    case A_LEDC_HSTIMER2_CONF_REG:
    case A_LEDC_HSTIMER3_CONF_REG:
    case A_LEDC_LSTIMER0_CONF_REG:
    case A_LEDC_LSTIMER1_CONF_REG:
    case A_LEDC_LSTIMER2_CONF_REG:
    case A_LEDC_LSTIMER3_CONF_REG:
    {
        int chn = (addr - A_LEDC_HSTIMER0_CONF_REG) / 0x8;
        bool reset = value & (1U << 24);
        bool pause = value & (1U << 23);
        bool update = chn >= 4 && (value & (1U << 26));
        s->timer_conf_reg[chn] = value & ~(1U << 24);
        if (chn >= 4) {
            s->timer_conf_reg[chn] &= ~(1U << 26);
        }

        int duty_res = value & ((1 << 5) - 1); /* get duty resolution from timer config */
        s->duty_res[chn] = duty_res;
        if( duty_res == 0 || duty_res > 20 ) {
            writeReg((s->iomem.addr & 0x000FFFFF) + addr,
                     esp32_ledc_pack_timer(0, duty_res, update, reset,
                                           pause));
            return;
        }

        int div = (value & 0x007FFFE0) >> 5;
        int source_freq = 0;

        int clk_sel = value & 0x02000000;  //LEDC_TICK_SEL_HSTIMER - LEDC_TICK_SEL_LSTIMER
        if( chn < 4 )//HSTimer
        {
            if( clk_sel ) source_freq = 80000000L; //APB_CLK
            else          source_freq =  1000000L; //REF_TICK
        }
        else //LSTimer
        {
            if( clk_sel ){
                if( s->conf_reg) source_freq = 80000000L; //APB_CLK
                else             source_freq =  8000000L; //RC_FAST_CLK
            }else                source_freq =  1000000L; //REF_TICK
        }
        double divider = div / 256.0;
        double calculated_freq = divider
            ? source_freq / (divider * (1U << duty_res))
            : 0;
        uint32_t freq = calculated_freq > LEDC_TIMER_BRIDGE_FREQ_MASK
            ? LEDC_TIMER_BRIDGE_FREQ_MASK
            : (uint32_t)calculated_freq;
        uint64_t timer_data = esp32_ledc_pack_timer(freq, duty_res,
                                                    update, reset, pause);
        writeReg((s->iomem.addr & 0x000FFFFF) + addr, timer_data);
    }break;

    case A_LEDC_HSCH0_CONF0_REG:
    case A_LEDC_HSCH1_CONF0_REG:
    case A_LEDC_HSCH2_CONF0_REG:
    case A_LEDC_HSCH3_CONF0_REG:
    case A_LEDC_HSCH4_CONF0_REG:
    case A_LEDC_HSCH5_CONF0_REG:
    case A_LEDC_HSCH6_CONF0_REG:
    case A_LEDC_HSCH7_CONF0_REG:
    case A_LEDC_LSCH0_CONF0_REG:
    case A_LEDC_LSCH1_CONF0_REG:
    case A_LEDC_LSCH2_CONF0_REG:
    case A_LEDC_LSCH3_CONF0_REG:
    case A_LEDC_LSCH4_CONF0_REG:
    case A_LEDC_LSCH5_CONF0_REG:
    case A_LEDC_LSCH6_CONF0_REG:
    case A_LEDC_LSCH7_CONF0_REG:
    {
        int channel = (addr - A_LEDC_HSCH0_CONF0_REG) / 0x14;
        s->channel_conf0_reg[channel] = value;
        writeReg((s->iomem.addr & 0x000FFFFF) + addr, value);
        break;
    }

    case A_LEDC_HSCH0_DUTY_REG:
    case A_LEDC_HSCH1_DUTY_REG:
    case A_LEDC_HSCH2_DUTY_REG:
    case A_LEDC_HSCH3_DUTY_REG:
    case A_LEDC_HSCH4_DUTY_REG:
    case A_LEDC_HSCH5_DUTY_REG:
    case A_LEDC_HSCH6_DUTY_REG:
    case A_LEDC_HSCH7_DUTY_REG:
    case A_LEDC_LSCH0_DUTY_REG:
    case A_LEDC_LSCH1_DUTY_REG:
    case A_LEDC_LSCH2_DUTY_REG:
    case A_LEDC_LSCH3_DUTY_REG:
    case A_LEDC_LSCH4_DUTY_REG:
    case A_LEDC_LSCH5_DUTY_REG:
    case A_LEDC_LSCH6_DUTY_REG:
    case A_LEDC_LSCH7_DUTY_REG:
    {
        uint32_t duty = esp32_ledc_get_permille(s, value, addr);
        writeReg( (s->iomem.addr & 0x000FFFFF)+addr, duty );
        break;
    }
    }
}

static const MemoryRegionOps esp32_ledc_ops = {
        .read =  esp32_ledc_read,
        .write = esp32_ledc_write,
        .endianness = DEVICE_LITTLE_ENDIAN,
};

static void esp32_ledc_realize(DeviceState *dev, Error **errp)
{
    //Esp32LEDCState *s = ESP32_LEDC(dev);
    //for (int i = 0; i < ESP32_LEDC_CHANNEL_CNT; i++) {
    //    qdev_realize(DEVICE(&s->led[i]), NULL, &error_fatal);
    //}
}

static void esp32_ledc_init(Object *obj)
{
    Esp32LEDCState *s = ESP32_LEDC(obj);
    SysBusDevice *sbd = SYS_BUS_DEVICE(obj);
    memory_region_init_io(&s->iomem, obj, &esp32_ledc_ops, s,
                          TYPE_ESP32_LEDC, ESP32_LEDC_REGS_SIZE);
    sysbus_init_mmio(sbd, &s->iomem);
    //for (int i = 0; i < ESP32_LEDC_CHANNEL_CNT; i++) {
    //    object_initialize_child(obj, g_strdup_printf("led%d", i + 1), &s->led[i], TYPE_LED);
    //    s->led[i].color = (char *)"blue";
    //}
}

static void esp32_ledc_class_init(ObjectClass *klass, void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    dc->realize = esp32_ledc_realize;
}

static const TypeInfo esp32_ledc_info = {
        .name = TYPE_ESP32_LEDC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(Esp32LEDCState),
        .instance_init = esp32_ledc_init,
        .class_init = esp32_ledc_class_init
};

static void esp32_ledc_register_types(void)
{
    type_register_static(&esp32_ledc_info);
}

type_init(esp32_ledc_register_types)
