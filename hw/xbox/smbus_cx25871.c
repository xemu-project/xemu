/*
 * QEMU SMBus Conexant CX25871 Video Encoder
 *
 * Copyright (c) 2012 espes
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "qemu/osdep.h"
#include "hw/hw.h"
#include "hw/qdev-properties.h"
#include "hw/i2c/i2c.h"
#include "hw/i2c/smbus_slave.h"
#include "smbus.h"
#include "qapi/error.h"
#include "migration/vmstate.h"
#include "hw/xbox/nv2a/nv2a.h"

#define TYPE_SMBUS_CX25871 "smbus-cx25871"
#define SMBUS_CX25871(obj) OBJECT_CHECK(SMBusCX25871Device, (obj), TYPE_SMBUS_CX25871)

// #define DEBUG
#ifdef DEBUG
# define DPRINTF(format, ...) printf(format, ## __VA_ARGS__)
#else
# define DPRINTF(format, ...) do { } while (0)
#endif

#define CX_CRYSTAL_FREQ_HZ 13500000ULL

#define CX_REG_HDTV 0x2E
#define CX_HDTV_EN 0x80
#define CX_RASTER_SEL_MASK 0x03
#define CX_RASTER_SEL_1080I 0x03

#define CX_REG_PLL_CTRL 0x3A
#define CX_HALF_CLKO 0x08
#define CX_PLL_DIV10 0x04

#define CX_REG_TIMING 0x6C
#define CX_TIMING_RST 0x80

#define CX_REG_PLL_FRACT_LO 0x9C
#define CX_REG_PLL_FRACT_HI 0x9E

#define CX_REG_PLL_INT 0xA0
#define CX_PLL_INT_MASK 0x3F

typedef struct SMBusCX25871Device {
    SMBusDevice smbusdev;
    uint8_t registers[256];
    uint8_t cmd;
} SMBusCX25871Device;

static SMBusCX25871Device *conexant_device = NULL;

/*
 * Output clock per datasheet section 1.3.6:
 * Fclk = Fxtal * (PLL_INT + PLL_FRACT / 2^16) / (PLL_DIV10 ? 10 : 6).
 * HALF_CLKO halves the clock driven out to the graphics controller.
 */
static uint32_t smbus_cx25871_output_clock_hz(const uint8_t *regs)
{
    uint64_t pll = ((uint64_t)(regs[CX_REG_PLL_INT] & CX_PLL_INT_MASK) << 16) |
                   (regs[CX_REG_PLL_FRACT_HI] << 8) | regs[CX_REG_PLL_FRACT_LO];
    uint64_t divider = (regs[CX_REG_PLL_CTRL] & CX_PLL_DIV10) ? 10 : 6;

    if (regs[CX_REG_PLL_CTRL] & CX_HALF_CLKO) {
        divider *= 2;
    }

    return CX_CRYSTAL_FREQ_HZ * pll / (divider << 16);
}

/* Set after the last register write of a mode change, see datasheet 1.3.4. */
static void smbus_cx25871_timing_reset(SMBusCX25871Device *cx)
{
    uint8_t hdtv = cx->registers[CX_REG_HDTV];
    bool interlaced = (hdtv & CX_HDTV_EN) &&
                      (hdtv & CX_RASTER_SEL_MASK) == CX_RASTER_SEL_1080I;

    cx->registers[CX_REG_TIMING] &= ~CX_TIMING_RST;

    nv2a_set_video_encoder_timing(
        smbus_cx25871_output_clock_hz(cx->registers), interlaced);
}

static void smbus_cx25871_quick_cmd(SMBusDevice *dev, uint8_t read)
{
    DPRINTF("smbus_cx25871_quick_cmd: addr=0x%02x read=%d\n", dev->i2c.address, read);
}

static int smbus_cx25871_write_data(SMBusDevice *dev, uint8_t *buf, uint8_t len)
{
    SMBusCX25871Device *cx = SMBUS_CX25871(dev);

    cx->cmd = buf[0];
    uint8_t cmd = cx->cmd;
    buf++;
    len--;

    if (len < 1) return 0;

    DPRINTF("smbus_cx25871_write_data: addr=0x%02x cmd=0x%02x val=0x%02x\n",
            dev->i2c.address, cmd, buf[0]);

    uint8_t count = MIN(len, 256 - cmd);
    memcpy(cx->registers + cmd, buf, count);

    if (cmd <= CX_REG_TIMING && cmd + count > CX_REG_TIMING &&
        (cx->registers[CX_REG_TIMING] & CX_TIMING_RST)) {
        smbus_cx25871_timing_reset(cx);
    }

    return 0;
}

static uint8_t smbus_cx25871_receive_byte(SMBusDevice *dev)
{
    SMBusCX25871Device *cx = SMBUS_CX25871(dev);
    DPRINTF("smbus_cx25871_receive_byte: addr=0x%02x cmd=0x%02x\n",
            dev->i2c.address, cx->cmd);
    return cx->registers[cx->cmd++];
}

static void smbus_cx25871_realize(DeviceState *dev, Error **errp)
{
    SMBusCX25871Device *cx = SMBUS_CX25871(dev);
    memset(cx->registers, 0, 256);
    cx->cmd = 0;
}

static const VMStateDescription vmstate_smbus_cx25871 = {
    .name = TYPE_SMBUS_CX25871,
    .version_id = 1,
    .minimum_version_id = 1,
    .fields = (const VMStateField[]){
        VMSTATE_SMBUS_DEVICE(smbusdev, SMBusCX25871Device),
        VMSTATE_UINT8_ARRAY(registers, SMBusCX25871Device, 256),
        VMSTATE_UINT8(cmd, SMBusCX25871Device),
        VMSTATE_END_OF_LIST()
    }
};

static void smbus_cx25871_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    SMBusDeviceClass *sc = SMBUS_DEVICE_CLASS(klass);

    dc->vmsd = &vmstate_smbus_cx25871;
    dc->realize = smbus_cx25871_realize;
    sc->quick_cmd = smbus_cx25871_quick_cmd;
    sc->receive_byte = smbus_cx25871_receive_byte;
    sc->write_data = smbus_cx25871_write_data;
}

static TypeInfo smbus_cx25871_info = {
    .name = TYPE_SMBUS_CX25871,
    .parent = TYPE_SMBUS_DEVICE,
    .instance_size = sizeof(SMBusCX25871Device),
    .class_init = smbus_cx25871_class_init,
};

static void smbus_cx25871_register_devices(void)
{
    type_register_static(&smbus_cx25871_info);
}

type_init(smbus_cx25871_register_devices)

void smbus_cx25871_init(I2CBus *smbus, int address)
{
    DeviceState *dev;
    dev = qdev_new(TYPE_SMBUS_CX25871);
    qdev_prop_set_uint8(dev, "address", address);
    qdev_realize_and_unref(dev, (BusState *)smbus, &error_fatal);

    Object *obj = object_resolve_path_type("", TYPE_SMBUS_CX25871, NULL);
    if (obj) {
        conexant_device = SMBUS_CX25871(obj);
    }
}

void smbus_cx25871_notify_vblank(void)
{
    if (unlikely(!conexant_device)) {
        return;
    }

#define FIELD_CNT_MASK 0x0F
    conexant_device->registers[0x06] =
        (conexant_device->registers[0x06] & (~FIELD_CNT_MASK)) |
        ((conexant_device->registers[0x06] + 1) & FIELD_CNT_MASK);
#undef FIELD_CNT_MASK
}
