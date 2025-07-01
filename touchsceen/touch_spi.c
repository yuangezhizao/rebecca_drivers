/*
 * touch_spi.c
 *
 * Copyright (c) 2015 LGE.
 *
 * author : hoyeon.jang@lge.com
 *
 * This software is licensed under the terms of the GNU General Public
 * License version 2, as published by the Free Software Foundation, and
 * may be copied, distributed, and modified under those terms.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 */

#include <linux/platform_device.h>
#include <linux/spi/spi.h>

/*
 *  Include to touch core Header File
 */
#include <touch_core.h>
#include <touch_hwif.h>
#include <touch_spi.h>

int touch_spi_read(struct spi_device *spi, struct touch_bus_msg *msg)
{
	return 0;
}

int touch_spi_write(struct spi_device *spi, struct touch_bus_msg *msg)
{
	return 0;
}

int touch_spi_xfer(struct spi_device *spi, struct touch_xfer_msg *xfer)
{
	return 0;
}

// static int touch_spi_remove(struct spi_device *spi)
void touch_spi_remove(struct spi_device *spi)
{
	TOUCH_TRACE();
	// return 0;
}

#if defined(CONFIG_SECURE_TOUCH) && (0)
int touch_spi_get(struct touch_core_data *ts)
{
	return 0;
}

void touch_spi_set(struct touch_core_data *ts)
{
	// pass
}
#endif

int touch_spi_device_init(struct touch_hwif *hwif, void *driver)
{
	return 0;
}

void touch_spi_device_exit(struct touch_hwif *hwif)
{
	// pass
}
