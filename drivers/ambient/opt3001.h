#ifndef _OPT3001_H_
#define _OPT3001_H_

#include <linux/device.h>
#include <linux/i2c.h>
#include <linux/iio/iio.h>

/* OPT3001 register addresses */
#define OPT3001_RESULT			0x00
#define OPT3001_CONFIGURATION		0x01
#define OPT3001_LOW_LIMIT		0x02
#define OPT3001_HIGH_LIMIT		0x03
#define OPT3001_MANUFACTURER_ID		0x7E
#define OPT3001_DEVICE_ID		0x7F

/* Configuration register bit definitions */
#define OPT3001_CONFIGURATION_RN_MASK		(0xF << 12)
#define OPT3001_CONFIGURATION_RN_AUTO		(0xC << 12)
#define OPT3001_CONFIGURATION_CT		BIT(11)
#define OPT3001_CONFIGURATION_M_MASK		(3 << 9)
#define OPT3001_CONFIGURATION_M_SHUTDOWN	(0 << 9)
#define OPT3001_CONFIGURATION_M_SINGLE		(1 << 9)
#define OPT3001_CONFIGURATION_M_CONTINUOUS	(2 << 9)
#define OPT3001_CONFIGURATION_OVF		BIT(8)
#define OPT3001_CONFIGURATION_CRF		BIT(7)
#define OPT3001_CONFIGURATION_FH		BIT(6)
#define OPT3001_CONFIGURATION_FL		BIT(5)
#define OPT3001_CONFIGURATION_L			BIT(4)
#define OPT3001_CONFIGURATION_POL		BIT(3)
#define OPT3001_CONFIGURATION_ME		BIT(2)
#define OPT3001_CONFIGURATION_FC_MASK		(3 << 0)

/* Device identification */
#define OPT3001_MANUFACTURER_ID_TI		0x5449
#define OPT3001_DEVICE_ID_OPT3001		0x3001

/* Timing constants */
#define OPT3001_RESULT_READY_SHORT		150	/* μs */
#define OPT3001_RESULT_READY_LONG		800	/* μs */

/* Function prototypes */
struct opt3001;

int opt3001_read_raw(struct iio_dev *iio, struct iio_chan_spec const *chan,
             int *val, int *val2, long mask);
int opt3001_write_raw(struct iio_dev *iio, struct iio_chan_spec const *chan,
              int val, int val2, long mask);

#endif /* _OPT3001_H_ */