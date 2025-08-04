// SPDX-License-Identifier: GPL-2.0
/*
 * opt3001.c - Texas Instruments OPT3001 Light Sensor
 *
 * Copyright (C) 2014 Texas Instruments Incorporated - http://www.ti.com/
 *
 * Author: Andreas Dannenberg <dannenberg@ti.com>
 * Based on previous work from: Felipe Balbi <balbi@ti.com>
 *
 * Modified for Rebecca Project with automatic backlight control
 */

 #include <linux/bitops.h>
 #include <linux/delay.h>
 #include <linux/device.h>
 #include <linux/i2c.h>
 #include <linux/interrupt.h>
 #include <linux/irq.h>
 #include <linux/kernel.h>
 #include <linux/module.h>
 #include <linux/mutex.h>
 #include <linux/slab.h>
 #include <linux/types.h>
 #include <linux/iio/events.h>
 #include <linux/iio/iio.h>
 #include <linux/iio/sysfs.h>
 #include <linux/of.h>
 #include <linux/of_gpio.h>
 #include <linux/workqueue.h>
 #include <linux/fs.h>
 
 #define OPT3001_RESULT		0x00
 #define OPT3001_CONFIGURATION	0x01
 #define OPT3001_LOW_LIMIT	0x02
 #define OPT3001_HIGH_LIMIT	0x03
 #define OPT3001_MANUFACTURER_ID	0x7e
 #define OPT3001_DEVICE_ID	0x7f
 
 #define OPT3001_CONFIGURATION_RN_MASK	(0xf << 12)
 #define OPT3001_CONFIGURATION_RN_AUTO	(0xc << 12)
 
 #define OPT3001_CONFIGURATION_CT	BIT(11)
 
 #define OPT3001_CONFIGURATION_M_MASK	(3 << 9)
 #define OPT3001_CONFIGURATION_M_SHUTDOWN (0 << 9)
 #define OPT3001_CONFIGURATION_M_SINGLE	(1 << 9)
 #define OPT3001_CONFIGURATION_M_CONTINUOUS (2 << 9) /* also 3 << 9 */
 
 #define OPT3001_CONFIGURATION_OVF	BIT(8)
 #define OPT3001_CONFIGURATION_CRF	BIT(7)
 #define OPT3001_CONFIGURATION_FH	BIT(6)
 #define OPT3001_CONFIGURATION_FL	BIT(5)
 #define OPT3001_CONFIGURATION_L		BIT(4)
 #define OPT3001_CONFIGURATION_POL	BIT(3)
 #define OPT3001_CONFIGURATION_ME	BIT(2)
 
 #define OPT3001_CONFIGURATION_FC_MASK	(3 << 0)
 
 /* Timeouts */
 #define OPT3001_RESULT_READY_SHORT	150
 #define OPT3001_RESULT_READY_LONG	800
 
 /* Backlight control */
 #define BACKLIGHT_PATH "/sys/class/backlight/1f00130000.dsi.0/brightness"
 #define MAX_BRIGHTNESS 2047
 #define MIN_BRIGHTNESS 50
 
 struct opt3001 {
     struct i2c_client	*client;
     struct device		*dev;
 
     struct mutex		lock;
     bool			ok_to_ignore_lock;
     bool			result_ready;
     u32			int_time;
     u32			mode;
     u16			high_thresh_mantissa;
     u16			low_thresh_mantissa;
     u8			high_thresh_exp;
     u8			low_thresh_exp;
     u16			result;  // 添加缺失的result成员
 
     bool			use_irq;
     struct completion	result_ready_complete;
     
     /* Backlight control */
     struct delayed_work	backlight_work;
     u32			last_lux;
     bool			backlight_enabled;
     u32			min_lux;
     u32			max_lux;
 };
 
 struct opt3001_scale {
     int	val;
     int	val2;
 };
 
 static const struct opt3001_scale opt3001_scales[] = {
     {
         .val = 0,
         .val2 = 40,
     },
     {
         .val = 0,
         .val2 = 80,
     },
     {
         .val = 0,
         .val2 = 160,
     },
     {
         .val = 0,
         .val2 = 320,
     },
     {
         .val = 0,
         .val2 = 640,
     },
     {
         .val = 1,
         .val2 = 280,
     },
     {
         .val = 2,
         .val2 = 560,
     },
     {
         .val = 5,
         .val2 = 120,
     },
     {
         .val = 10,
         .val2 = 240,
     },
     {
         .val = 20,
         .val2 = 480,
     },
     {
         .val = 40,
         .val2 = 960,
     },
     {
         .val = 81,
         .val2 = 920,
     },
 };
 
 static int opt3001_find_scale(const struct opt3001 *opt, int val,
         int val2, u8 *exponent)
 {
     int i;
 
     for (i = 0; i < ARRAY_SIZE(opt3001_scales); i++) {
         if (val <= opt3001_scales[i].val &&
             val2 <= opt3001_scales[i].val2) {
             *exponent = i;
             return 0;
         }
     }
 
     return -EINVAL;
 }
 
 static void opt3001_to_iio_ret(struct opt3001 *opt, u8 exponent,
         u16 mantissa, int *val, int *val2)
 {
     int lux;
 
     lux = 10 * (mantissa << exponent);
     *val = lux / 1000;
     *val2 = (lux - (*val * 1000)) * 1000;
 }
 
 static void opt3001_set_mode(struct opt3001 *opt, u16 *reg, u16 mode)
 {
     *reg &= ~OPT3001_CONFIGURATION_M_MASK;
     *reg |= mode;
     opt->mode = mode;
 }
 
 static IIO_CONST_ATTR_INT_TIME_AVAIL("0.1 0.8");
 
 static struct attribute *opt3001_attributes[] = {
     &iio_const_attr_integration_time_available.dev_attr.attr,
     NULL
 };
 
 static const struct attribute_group opt3001_attribute_group = {
     .attrs = opt3001_attributes,
 };
 
 static const struct iio_event_spec opt3001_event_spec[] = {
     {
         .type = IIO_EV_TYPE_THRESH,
         .dir = IIO_EV_DIR_RISING,
         .mask_separate = BIT(IIO_EV_INFO_VALUE) |
             BIT(IIO_EV_INFO_ENABLE),
     },
     {
         .type = IIO_EV_TYPE_THRESH,
         .dir = IIO_EV_DIR_FALLING,
         .mask_separate = BIT(IIO_EV_INFO_VALUE) |
             BIT(IIO_EV_INFO_ENABLE),
     },
 };
 
 static const struct iio_chan_spec opt3001_channels[] = {
     {
         .type = IIO_LIGHT,
         .info_mask_separate = BIT(IIO_CHAN_INFO_PROCESSED) |
                 BIT(IIO_CHAN_INFO_INT_TIME),
         .event_spec = opt3001_event_spec,
         .num_event_specs = ARRAY_SIZE(opt3001_event_spec),
     },
     IIO_CHAN_SOFT_TIMESTAMP(1),
 };
 
 static int opt3001_get_lux(struct opt3001 *opt, int *val, int *val2)
 {
     int ret;
     u16 mantissa;
     u16 reg;
     u8 exponent;
     u16 value;
     long timeout;
 
     if (!opt->use_irq) {
         ret = i2c_smbus_read_word_swapped(opt->client,
                           OPT3001_CONFIGURATION);
         if (ret < 0) {
             dev_err(opt->dev, "failed to read register %02x\n",
                     OPT3001_CONFIGURATION);
             return ret;
         }
 
         reg = ret;
         opt3001_set_mode(opt, &reg, OPT3001_CONFIGURATION_M_SINGLE);
 
         ret = i2c_smbus_write_word_swapped(opt->client,
                            OPT3001_CONFIGURATION,
                            reg);
         if (ret < 0) {
             dev_err(opt->dev, "failed to write register %02x\n",
                     OPT3001_CONFIGURATION);
             return ret;
         }
 
         if (opt->int_time == OPT3001_RESULT_READY_SHORT)
             timeout = msecs_to_jiffies(OPT3001_RESULT_READY_SHORT);
         else
             timeout = msecs_to_jiffies(OPT3001_RESULT_READY_LONG);
 
         msleep(timeout);
     } else {
         /* Using IRQ to know when the conversion is complete */
         timeout = msecs_to_jiffies(OPT3001_RESULT_READY_LONG);
         ret = wait_for_completion_timeout(&opt->result_ready_complete,
                           timeout);
         if (ret == 0)
             return -ETIMEDOUT;
         else if (ret < 0)
             return ret;
 
         opt->result_ready = false;
     }
 
     ret = i2c_smbus_read_word_swapped(opt->client, OPT3001_RESULT);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_RESULT);
         return ret;
     }
 
     value = ret;
     mantissa = value & 0xfff;
     exponent = (value >> 12) & 0xf;
 
     opt3001_to_iio_ret(opt, exponent, mantissa, val, val2);
 
     return IIO_VAL_INT_PLUS_MICRO;
 }
 
 static int opt3001_get_int_time(struct opt3001 *opt, int *val, int *val2)
 {
     *val = 0;
     *val2 = opt->int_time;
 
     return IIO_VAL_INT_PLUS_MICRO;
 }
 
 static int opt3001_set_int_time(struct opt3001 *opt, int time)
 {
     int ret;
     u16 reg;
 
     ret = i2c_smbus_read_word_swapped(opt->client,
                       OPT3001_CONFIGURATION);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_CONFIGURATION);
         return ret;
     }
 
     reg = ret;
 
     switch (time) {
     case OPT3001_RESULT_READY_SHORT:
         reg &= ~OPT3001_CONFIGURATION_CT;
         opt->int_time = OPT3001_RESULT_READY_SHORT;
         break;
     case OPT3001_RESULT_READY_LONG:
         reg |= OPT3001_CONFIGURATION_CT;
         opt->int_time = OPT3001_RESULT_READY_LONG;
         break;
     default:
         return -EINVAL;
     }
 
     return i2c_smbus_write_word_swapped(opt->client,
                         OPT3001_CONFIGURATION,
                         reg);
 }
 
 /* Backlight control functions */
 static int opt3001_write_backlight(u32 brightness)
 {
     struct file *file;
     char buf[16];
     int len;
     loff_t pos = 0;
     int ret;

    pr_info("opt3001: Writing brightness value: %u\n", brightness);

    if (brightness > MAX_BRIGHTNESS)
        brightness = MAX_BRIGHTNESS;
    if (brightness < MIN_BRIGHTNESS)
        brightness = MIN_BRIGHTNESS;

    file = filp_open(BACKLIGHT_PATH, O_WRONLY, 0);
    if (IS_ERR(file)) {
        pr_err("opt3001: Failed to open backlight file: %ld\n", PTR_ERR(file));
        return PTR_ERR(file);
    }

    len = snprintf(buf, sizeof(buf), "%u\n", brightness);  /* 添加换行符 */
    ret = kernel_write(file, buf, len, &pos);
    
    filp_close(file, NULL);

    if (ret != len) {
        pr_err("opt3001: Failed to write backlight value: wrote %d, expected %d\n", 
               ret, len);
        return -EIO;
    }

    pr_info("opt3001: Successfully wrote brightness: %u\n", brightness);
    return 0;
 }
 
 static u32 opt3001_lux_to_brightness(u32 lux, u32 min_lux, u32 max_lux)
 {
     u32 brightness;
    
    /* 使用对数映射，更符合人眼感知 */
    if (lux <= min_lux) {
        brightness = MIN_BRIGHTNESS;
    } else if (lux >= max_lux) {
        brightness = MAX_BRIGHTNESS;
    } else {
        /* 线性映射，但使用更合理的范围 */
        u32 lux_range = max_lux - min_lux;
        u32 brightness_range = MAX_BRIGHTNESS - MIN_BRIGHTNESS;
        
        brightness = MIN_BRIGHTNESS + 
            ((lux - min_lux) * brightness_range) / lux_range;
    }
    
    pr_debug("opt3001: lux=%u -> brightness=%u (min_lux=%u, max_lux=%u)\n", 
             lux, brightness, min_lux, max_lux);
    
    return brightness;
 }
 
 static void opt3001_backlight_work(struct work_struct *work)
 {
     struct opt3001 *opt = container_of(work, struct opt3001, 
                        backlight_work.work);
     int ret;
     u16 value;
     u16 mantissa;
     u8 exponent;
     u32 lux, brightness;

     if (!opt->backlight_enabled)
         return;

     mutex_lock(&opt->lock);
    
    /* 确保设备处于连续测量模式 */
    ret = i2c_smbus_read_word_swapped(opt->client, OPT3001_CONFIGURATION);
    if (ret < 0) {
        dev_err(opt->dev, "Failed to read configuration: %d\n", ret);
        goto out_unlock;
    }
    
    /* 如果不在连续模式，则设置为连续模式 */
    if ((ret & OPT3001_CONFIGURATION_M_MASK) != OPT3001_CONFIGURATION_M_CONTINUOUS) {
        u16 reg = ret;
        opt3001_set_mode(opt, &reg, OPT3001_CONFIGURATION_M_CONTINUOUS);
        ret = i2c_smbus_write_word_swapped(opt->client, OPT3001_CONFIGURATION, reg);
        if (ret < 0) {
            dev_err(opt->dev, "Failed to set continuous mode: %d\n", ret);
            goto out_unlock;
        }
        /* 等待第一次测量完成 */
        msleep(opt->int_time);
    }
    
    /* 直接读取结果寄存器 */
    ret = i2c_smbus_read_word_swapped(opt->client, OPT3001_RESULT);
    if (ret < 0) {
        dev_err(opt->dev, "Failed to read result: %d\n", ret);
        goto out_unlock;
    }
    
    value = ret;
    mantissa = value & 0xfff;
    exponent = (value >> 12) & 0xf;
    
    /* 转换为 lux 值 */
    lux = 10 * (mantissa << exponent) / 1000;
    
    mutex_unlock(&opt->lock);

    /* 避免频繁更新 */
    if (abs((int)lux - (int)opt->last_lux) < 50 && opt->last_lux != 0)
        goto reschedule;

    opt->last_lux = lux;
    brightness = opt3001_lux_to_brightness(lux, opt->min_lux, opt->max_lux);
    
    ret = opt3001_write_backlight(brightness);
    if (ret == 0) {
        dev_info(opt->dev, "Updated backlight: lux=%u, brightness=%u\n", 
            lux, brightness);
    }

reschedule:
    /* Schedule next update */
    schedule_delayed_work(&opt->backlight_work, msecs_to_jiffies(1000));
    return;

out_unlock:
    mutex_unlock(&opt->lock);
    /* 出错时也要重新调度，以便恢复 */
    schedule_delayed_work(&opt->backlight_work, msecs_to_jiffies(2000));
 }
 
 static int opt3001_read_raw(struct iio_dev *iio,
         struct iio_chan_spec const *chan, int *val, int *val2,
         long mask)
 {
     struct opt3001 *opt = iio_priv(iio);
     int ret;
 
     if (chan->type != IIO_LIGHT)
         return -EINVAL;
 
     mutex_lock(&opt->lock);
 
     switch (mask) {
     case IIO_CHAN_INFO_PROCESSED:
         ret = opt3001_get_lux(opt, val, val2);
         break;
     case IIO_CHAN_INFO_INT_TIME:
         ret = opt3001_get_int_time(opt, val, val2);
         break;
     default:
         ret = -EINVAL;
     }
 
     mutex_unlock(&opt->lock);
 
     return ret;
 }
 
 static int opt3001_write_raw(struct iio_dev *iio,
         struct iio_chan_spec const *chan, int val, int val2,
         long mask)
 {
     struct opt3001 *opt = iio_priv(iio);
     int ret;
 
     if (chan->type != IIO_LIGHT)
         return -EINVAL;
 
     if (mask != IIO_CHAN_INFO_INT_TIME)
         return -EINVAL;
 
     if (val != 0)
         return -EINVAL;
 
     mutex_lock(&opt->lock);
     ret = opt3001_set_int_time(opt, val2);
     mutex_unlock(&opt->lock);
 
     return ret;
 }
 
 static int opt3001_read_event_value(struct iio_dev *iio,
         const struct iio_chan_spec *chan, enum iio_event_type type,
         enum iio_event_direction dir, enum iio_event_info info,
         int *val, int *val2)
 {
     struct opt3001 *opt = iio_priv(iio);
     int ret = IIO_VAL_INT_PLUS_MICRO;
 
     mutex_lock(&opt->lock);
 
     switch (dir) {
     case IIO_EV_DIR_RISING:
         opt3001_to_iio_ret(opt, opt->high_thresh_exp,
                 opt->high_thresh_mantissa, val, val2);
         break;
     case IIO_EV_DIR_FALLING:
         opt3001_to_iio_ret(opt, opt->low_thresh_exp,
                 opt->low_thresh_mantissa, val, val2);
         break;
     default:
         ret = -EINVAL;
     }
 
     mutex_unlock(&opt->lock);
 
     return ret;
 }
 
 static int opt3001_write_event_value(struct iio_dev *iio,
         const struct iio_chan_spec *chan, enum iio_event_type type,
         enum iio_event_direction dir, enum iio_event_info info,
         int val, int val2)
 {
     struct opt3001 *opt = iio_priv(iio);
     int ret;
 
     u16 mantissa;
     u16 value;
     u16 reg;
 
     u8 exponent;
 
     if (val < 0)
         return -EINVAL;
 
     mutex_lock(&opt->lock);
 
     ret = opt3001_find_scale(opt, val, val2, &exponent);
     if (ret < 0) {
         dev_err(opt->dev, "can't find scale for %d.%06u\n", val, val2);
         goto err;
     }
 
     mantissa = (((val * 1000) + (val2 / 1000)) / 10) >> exponent;
     value = (exponent << 12) | mantissa;
 
     switch (dir) {
     case IIO_EV_DIR_RISING:
         reg = OPT3001_HIGH_LIMIT;
         opt->high_thresh_mantissa = mantissa;
         opt->high_thresh_exp = exponent;
         break;
     case IIO_EV_DIR_FALLING:
         reg = OPT3001_LOW_LIMIT;
         opt->low_thresh_mantissa = mantissa;
         opt->low_thresh_exp = exponent;
         break;
     default:
         ret = -EINVAL;
         goto err;
     }
 
     ret = i2c_smbus_write_word_swapped(opt->client, reg, value);
     if (ret < 0) {
         dev_err(opt->dev, "failed to write register %02x\n", reg);
         goto err;
     }
 
 err:
     mutex_unlock(&opt->lock);
 
     return ret;
 }
 
 static int opt3001_read_event_config(struct iio_dev *iio,
         const struct iio_chan_spec *chan, enum iio_event_type type,
         enum iio_event_direction dir)
 {
     struct opt3001 *opt = iio_priv(iio);
 
     return opt->use_irq;
 }
 
 static int opt3001_write_event_config(struct iio_dev *iio,
         const struct iio_chan_spec *chan, enum iio_event_type type,
         enum iio_event_direction dir, int state)
 {
     struct opt3001 *opt = iio_priv(iio);
     int ret;
     u16 mode;
     u16 reg;
 
     if (state && !opt->use_irq) {
         dev_err(opt->dev,
             "no IRQ, can't enable event generation\n");
         return -EINVAL;
     }
 
     mutex_lock(&opt->lock);
 
     ret = i2c_smbus_read_word_swapped(opt->client,
                       OPT3001_CONFIGURATION);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_CONFIGURATION);
         goto err;
     }
 
     reg = ret;
 
     if (state) {
         mode = OPT3001_CONFIGURATION_M_CONTINUOUS;
         reg |= OPT3001_CONFIGURATION_L;
     } else {
         mode = OPT3001_CONFIGURATION_M_SHUTDOWN;
         reg &= ~OPT3001_CONFIGURATION_L;
     }
 
     opt3001_set_mode(opt, &reg, mode);
 
     ret = i2c_smbus_write_word_swapped(opt->client,
                        OPT3001_CONFIGURATION, reg);
     if (ret < 0) {
         dev_err(opt->dev, "failed to write register %02x\n",
                 OPT3001_CONFIGURATION);
         goto err;
     }
 
 err:
     mutex_unlock(&opt->lock);
 
     return ret;
 }
 
 static const struct iio_info opt3001_info = {
     .read_raw = opt3001_read_raw,
     .write_raw = opt3001_write_raw,
     .attrs = &opt3001_attribute_group,
     .read_event_value = opt3001_read_event_value,
     .write_event_value = opt3001_write_event_value,
     .read_event_config = opt3001_read_event_config,
     .write_event_config = opt3001_write_event_config,
 };
 
 static int opt3001_read_id(struct opt3001 *opt)
 {
     int ret;
 
     ret = i2c_smbus_read_word_swapped(opt->client,
                       OPT3001_MANUFACTURER_ID);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_MANUFACTURER_ID);
         return ret;
     }
 
     if (ret != 0x5449) {
         dev_err(opt->dev, "manufacturer ID 0x%04x doesn't match TI\n",
                 ret);
         return -ENODEV;
     }
 
     ret = i2c_smbus_read_word_swapped(opt->client, OPT3001_DEVICE_ID);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_DEVICE_ID);
         return ret;
     }
 
     if (ret != 0x3001) {
         dev_err(opt->dev, "device ID 0x%04x doesn't match OPT3001\n",
                 ret);
         return -ENODEV;
     }
 
     return 0;
 }
 
 static int opt3001_configure(struct opt3001 *opt)
 {
     int ret;
     u16 reg;
 
     ret = i2c_smbus_read_word_swapped(opt->client,
                       OPT3001_CONFIGURATION);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_CONFIGURATION);
         return ret;
     }
 
     reg = ret;
 
     /* Enable automatic full-scale setting mode */
     reg &= ~OPT3001_CONFIGURATION_RN_MASK;
     reg |= OPT3001_CONFIGURATION_RN_AUTO;
 
     /* Reflect status of the device's integration time setting */
     if (reg & OPT3001_CONFIGURATION_CT)
         opt->int_time = OPT3001_RESULT_READY_LONG;
     else
         opt->int_time = OPT3001_RESULT_READY_SHORT;
 
     /* Configure for shutdown mode initially */
     opt3001_set_mode(opt, &reg, OPT3001_CONFIGURATION_M_SHUTDOWN);
 
     ret = i2c_smbus_write_word_swapped(opt->client,
                        OPT3001_CONFIGURATION,
                        reg);
     if (ret < 0) {
         dev_err(opt->dev, "failed to write register %02x\n",
                 OPT3001_CONFIGURATION);
         return ret;
     }
 
     ret = i2c_smbus_read_word_swapped(opt->client,
                       OPT3001_LOW_LIMIT);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_LOW_LIMIT);
         return ret;
     }
 
     opt->low_thresh_mantissa = ret & 0xfff;
     opt->low_thresh_exp = ret >> 12;
 
     ret = i2c_smbus_read_word_swapped(opt->client,
                       OPT3001_HIGH_LIMIT);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_HIGH_LIMIT);
         return ret;
     }
 
     opt->high_thresh_mantissa = ret & 0xfff;
     opt->high_thresh_exp = ret >> 12;
 
     return 0;
 }
 
 static irqreturn_t opt3001_irq(int irq, void *_iio)
 {
     struct iio_dev *iio = _iio;
     struct opt3001 *opt = iio_priv(iio);
     int ret;
     bool wake_result_ready_queue = false;
 
     if (!opt->ok_to_ignore_lock)
         mutex_lock(&opt->lock);
 
     ret = i2c_smbus_read_word_swapped(opt->client,
                       OPT3001_CONFIGURATION);
     if (ret < 0) {
         dev_err(opt->dev, "failed to read register %02x\n",
                 OPT3001_CONFIGURATION);
         goto out;
     }
 
     if ((ret & OPT3001_CONFIGURATION_M_MASK) ==
             OPT3001_CONFIGURATION_M_CONTINUOUS) {
         if (ret & OPT3001_CONFIGURATION_FH)
             iio_push_event(iio,
                     IIO_MOD_EVENT_CODE(IIO_LIGHT, 0,
                             IIO_NO_MOD,
                             IIO_EV_TYPE_THRESH,
                             IIO_EV_DIR_RISING),
                     iio_get_time_ns(iio));
 
         if (ret & OPT3001_CONFIGURATION_FL)
             iio_push_event(iio,
                     IIO_MOD_EVENT_CODE(IIO_LIGHT, 0,
                             IIO_NO_MOD,
                             IIO_EV_TYPE_THRESH,
                             IIO_EV_DIR_FALLING),
                     iio_get_time_ns(iio));
     } else if (ret & OPT3001_CONFIGURATION_CRF) {
         ret = i2c_smbus_read_word_swapped(opt->client,
                           OPT3001_RESULT);
         if (ret < 0) {
             dev_err(opt->dev, "failed to read register %02x\n",
                     OPT3001_RESULT);
             goto out;
         }
         opt->result = ret;
         opt->result_ready = true;
         wake_result_ready_queue = true;
     }
 
 out:
     if (!opt->ok_to_ignore_lock)
         mutex_unlock(&opt->lock);
 
     if (wake_result_ready_queue)
         complete(&opt->result_ready_complete);
 
     return IRQ_HANDLED;
 }
 
 /* Sysfs attributes for backlight control */
 static ssize_t backlight_enabled_show(struct device *dev,
                       struct device_attribute *attr, char *buf)
 {
     struct iio_dev *iio = dev_to_iio_dev(dev);
     struct opt3001 *opt = iio_priv(iio);
 
     return sprintf(buf, "%d\n", opt->backlight_enabled);
 }
 
 static ssize_t backlight_enabled_store(struct device *dev,
                        struct device_attribute *attr,
                        const char *buf, size_t len)
 {
     struct iio_dev *iio = dev_to_iio_dev(dev);
     struct opt3001 *opt = iio_priv(iio);
     bool enabled;
     int ret;
 
     ret = kstrtobool(buf, &enabled);  
     if (ret)
         return ret;
 
     mutex_lock(&opt->lock);
     opt->backlight_enabled = enabled;
     
     if (enabled) {
         schedule_delayed_work(&opt->backlight_work, 0);
     } else {
         cancel_delayed_work_sync(&opt->backlight_work);
     }
     mutex_unlock(&opt->lock);
 
     return len;
 }
 
 static ssize_t min_lux_show(struct device *dev,
                struct device_attribute *attr, char *buf)
 {
     struct iio_dev *iio = dev_to_iio_dev(dev);
     struct opt3001 *opt = iio_priv(iio);
 
     return sprintf(buf, "%u\n", opt->min_lux);
 }
 
 static ssize_t min_lux_store(struct device *dev,
                  struct device_attribute *attr,
                  const char *buf, size_t len)
 {
     struct iio_dev *iio = dev_to_iio_dev(dev);
     struct opt3001 *opt = iio_priv(iio);
     u32 val;
     int ret;
 
     ret = kstrtou32(buf, 10, &val);
     if (ret)
         return ret;
 
     mutex_lock(&opt->lock);
     opt->min_lux = val;
     mutex_unlock(&opt->lock);
 
     return len;
 }
 
 static ssize_t max_lux_show(struct device *dev,
                struct device_attribute *attr, char *buf)
 {
     struct iio_dev *iio = dev_to_iio_dev(dev);
     struct opt3001 *opt = iio_priv(iio);
 
     return sprintf(buf, "%u\n", opt->max_lux);
 }
 
 static ssize_t max_lux_store(struct device *dev,
                  struct device_attribute *attr,
                  const char *buf, size_t len)
 {
     struct iio_dev *iio = dev_to_iio_dev(dev);
     struct opt3001 *opt = iio_priv(iio);
     u32 val;
     int ret;
 
     ret = kstrtou32(buf, 10, &val);
     if (ret)
         return ret;
 
     mutex_lock(&opt->lock);
     opt->max_lux = val;
     mutex_unlock(&opt->lock);
 
     return len;
 }
 
 static DEVICE_ATTR_RW(backlight_enabled);
 static DEVICE_ATTR_RW(min_lux);
 static DEVICE_ATTR_RW(max_lux);
 
 static struct attribute *opt3001_backlight_attrs[] = {
     &dev_attr_backlight_enabled.attr,
     &dev_attr_min_lux.attr,
     &dev_attr_max_lux.attr,
     NULL,
 };
 
 static const struct attribute_group opt3001_backlight_group = {
     .name = "backlight_control",
     .attrs = opt3001_backlight_attrs,
 };
 
 static const struct attribute_group *opt3001_groups[] = {
     &opt3001_attribute_group,
     &opt3001_backlight_group,
     NULL,
 };
 
 static int opt3001_probe(struct i2c_client *client)
 {
     struct device *dev = &client->dev;
     struct iio_dev *iio;
     struct opt3001 *opt;
     int ret;
     u32 irq_gpio;
 
     iio = devm_iio_device_alloc(dev, sizeof(*opt));
     if (!iio)
         return -ENOMEM;
 
     opt = iio_priv(iio);
     opt->client = client;
     opt->dev = dev;
 
     mutex_init(&opt->lock);
     init_completion(&opt->result_ready_complete);
     INIT_DELAYED_WORK(&opt->backlight_work, opt3001_backlight_work);
 
     /* Initialize backlight control parameters */
     opt->backlight_enabled = true;
     opt->min_lux = 10;      /* Minimum lux for darkest environment */
     opt->max_lux = 1000;    /* Maximum lux for brightest environment */
     opt->last_lux = 0;
 
     i2c_set_clientdata(client, iio);
 
     ret = opt3001_read_id(opt);
     if (ret)
         return ret;
 
     ret = opt3001_configure(opt);
     if (ret)
         return ret;
 
     iio->name = "opt3001";
     iio->channels = opt3001_channels;
     iio->num_channels = ARRAY_SIZE(opt3001_channels);
     iio->modes = INDIO_DIRECT_MODE;
     iio->info = &opt3001_info;
 
     /* Check for interrupt GPIO */
     if (of_property_read_u32(dev->of_node, "irq-gpios", &irq_gpio) == 0) {
         ret = gpio_to_irq(irq_gpio);
         if (ret > 0) {
             ret = devm_request_threaded_irq(dev, ret, NULL,
                        opt3001_irq,
                        IRQF_TRIGGER_FALLING | IRQF_ONESHOT,
                        "opt3001", iio);
             if (ret) {
                 dev_err(dev, "failed to request IRQ #%d\n", 
                     client->irq);
                 return ret;
             }
             opt->use_irq = true;
         }
     } else {
         opt->use_irq = false;
     }
 
     ret = devm_iio_device_register(dev, iio);
     if (ret) {
         dev_err(dev, "failed to register IIO device\n");
         return ret;
     }
 
     /* Add custom attribute groups */
     ret = sysfs_create_groups(&dev->kobj, opt3001_groups);
     if (ret) {
         dev_err(dev, "failed to create sysfs groups\n");
         return ret;
     }
 
     /* Start backlight control */
     if (opt->backlight_enabled) {
         schedule_delayed_work(&opt->backlight_work, 
                       msecs_to_jiffies(2000));
     }
 
     dev_info(dev, "OPT3001 light sensor with backlight control ready\n");
 
     return 0;
 }
 
 static void opt3001_remove(struct i2c_client *client)
 {
     struct iio_dev *iio = i2c_get_clientdata(client);
     struct opt3001 *opt = iio_priv(iio);
 
     cancel_delayed_work_sync(&opt->backlight_work);
     sysfs_remove_groups(&client->dev.kobj, opt3001_groups);
 }
 
 static const struct i2c_device_id opt3001_id[] = {
     { "opt3001", 0 },
     { } /* Terminating entry */
 };
 MODULE_DEVICE_TABLE(i2c, opt3001_id);
 
 static const struct of_device_id opt3001_of_match[] = {
     { .compatible = "ti,opt3001" },
     {}
 };
 MODULE_DEVICE_TABLE(of, opt3001_of_match);
 
 static struct i2c_driver opt3001_driver = {
     .probe = opt3001_probe,
     .remove = opt3001_remove,
     .id_table = opt3001_id,
     .driver = {
         .name = "opt3001",
         .of_match_table = opt3001_of_match,
     },
 };
 
 module_i2c_driver(opt3001_driver);

MODULE_INFO(depends, "industrialio");
MODULE_LICENSE("GPL v2");
MODULE_AUTHOR("Andreas Dannenberg <dannenberg@ti.com>");
MODULE_DESCRIPTION("Texas Instruments OPT3001 Light Sensor Driver with Backlight Control");