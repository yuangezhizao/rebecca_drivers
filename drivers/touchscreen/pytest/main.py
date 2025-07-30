import fcntl
import struct
import time
from smbus2 import SMBus, i2c_msg
from gpiozero import DigitalOutputDevice

I2C_BUS = 1
I2C_ADDR = 0x28

# 定义常量
W_HEADER_SIZE_I2C = 2  # 写入头部大小
R_HEADER_SIZE_I2C = 0  # 读取头部大小
READ_CMD_SIZE = 6  # 读取命令大小
MAX_BUF_SIZE = 256  # 最大缓冲区大小
BUS_TEST_REG = 0x01C  # 总线测试寄存器地址

# 测试结果常量
IC_TEST_ADDR_NOT_VALID = -1

# 芯片信息寄存器地址
CHIP_INFO = 0x642
PT_INFO = 0x656

# 芯片信息偏移量
tc_version = 0
tc_product_id1 = 0x2
pt_info_channel = 0x5

# 启动检查相关寄存器
GDMA_CRC_RESULT = 0x05D
GDMA_CRC_PASS = 0x05E
INFO_PTR_ADDR = 0x01B
CRC_FIXED_VALUE = 0x800D800D

# SPECIAL Resister
SPECIAL_CHARGER_INFO = 0x4A
GLOVE_TOUCH_CTRL = 0x4B
GRAB_TOUCH_CTRL = 0xF6C

SERIAL_SPI_EN = 0xFE4
TC_CMD = 0xC00
tc_device_ctl = 0x0
tc_interrupt_ctl = 0x1
tc_interrupt_status = 0x2
tc_driving_ctl = 0x3


class SW42000Version:
    """SW42000 版本信息"""

    def __init__(self, data=None):
        if data and len(data) >= 4:
            self.minor = data[0]
            self.major = (data[1] >> 4) & 0xF
            self.build = data[1] & 0xF
            self.chip_id = data[2]
            self.protocol_ver = (data[3] >> 4) & 0xF
            self.reserved = data[3] & 0xF
        else:
            self.minor = 0
            self.major = 0
            self.build = 0
            self.chip_id = 0
            self.protocol_ver = 0
            self.reserved = 0


class SW42000PtInfo:
    """SW42000 PT信息"""

    def __init__(self, data=None):
        if data and len(data) >= 16:
            self.channel = data[0]
            self.chip_rev = data[4]
            self.sensor_ver = data[8]
            self.fpc_ver = data[12]
            self.pt_date_year = data[16] if len(data) > 16 else 0
            self.pt_date_month = data[17] if len(data) > 17 else 0
            self.pt_date_day = data[18] if len(data) > 18 else 0
            self.pt_time_hour = data[20] if len(data) > 20 else 0
            self.pt_time_min = data[21] if len(data) > 21 else 0
            self.pt_time_sec = data[22] if len(data) > 22 else 0
        else:
            self.channel = 0
            self.chip_rev = 0
            self.sensor_ver = 0
            self.fpc_ver = 0
            self.pt_date_year = 0
            self.pt_date_month = 0
            self.pt_date_day = 0
            self.pt_time_hour = 0
            self.pt_time_min = 0
            self.pt_time_sec = 0


class SW42000IcInfo:
    """SW42000 IC信息"""

    def __init__(self):
        self.version = SW42000Version()
        self.product_id = ""
        self.pt_info = SW42000PtInfo()


class SW42000:
    """SW42000 触摸屏驱动 Python 实现"""

    def __init__(self, bus_num=I2C_BUS, device_addr=I2C_ADDR, reset_pin=27):
        self.bus_num = bus_num
        self.device_addr = device_addr
        self.bus = None
        self.reg_debug = False  # 调试输出开关
        self.ic_info_data = SW42000IcInfo()  # 芯片信息
        self.reset_pin = reset_pin
        self.rst_gpio = None  # GPIO 控制对象

    def __enter__(self):
        self.bus = SMBus(self.bus_num)
        # 初始化复位引脚，默认为高电平
        try:
            self.rst_gpio = DigitalOutputDevice(self.reset_pin, initial_value=True)
            if self.reg_debug:
                print(f"GPIO {self.reset_pin} 初始化成功")
        except Exception as e:
            print(f"GPIO {self.reset_pin} 初始化失败: {e}")
            self.rst_gpio = None
        return self

    def __exit__(self, exc_type, exc_val, exc_tb):
        if self.bus:
            self.bus.close()
        if self.rst_gpio:
            self.rst_gpio.close()
            if self.reg_debug:
                print(f"GPIO {self.reset_pin} 资源已释放")

    def set_debug(self, debug=True):
        """设置调试输出"""
        self.reg_debug = debug

    def init(self):
        # 示例1：硬件复位测试
        print("\n1. 硬件复位测试...")
        reset_result = self.reset()
        if reset_result:
            print("硬件复位成功")
        else:
            print("硬件复位失败")

        # 示例2：总线读写测试
        print("\n2. 总线读写测试...")
        ic_test_result = self.ic_test(dfc_bus_test=True)
        if ic_test_result == 0:
            print("总线测试通过")
        elif ic_test_result == IC_TEST_ADDR_NOT_VALID:
            print("总线测试地址无效")
        else:
            print(f"总线测试失败，错误码: {ic_test_result}")

        # 示例3：IC信息读取测试
        print("\n3. IC信息读取测试...")
        ic_info_result = self.ic_info()
        if ic_info_result == 0:
            print("IC信息读取成功")
        else:
            print(f"IC信息读取失败，错误码: {ic_info_result}")

        # spi en 0
        if not self.write_value(SERIAL_SPI_EN, 0x00):
            print("SERIAL_SPI_EN 写入失败")
        else:
            print("SERIAL_SPI_EN 写入成功")

        if not self.write_value(TC_CMD + tc_device_ctl, 0x00):
            print("failed to write 'tc_device_ctrl'")

        if not self.write_value(TC_CMD + tc_interrupt_ctl, 0x00):
            print("failed to write 'tc_interrupt_ctrl'")

        if not self.write_value(SPECIAL_CHARGER_INFO, 0x00):
            print("failed to write 'spr_charger_sts'")

    def reset(self):
        """
        硬件复位触摸屏
        时序：拉低 1ms，然后等待 40ms

        Returns:
            bool: 成功返回 True，失败返回 False
        """
        if not self.rst_gpio:
            print("错误: GPIO 复位引脚未初始化")
            return False

        try:
            if self.reg_debug:
                print(f"开始硬件复位 (GPIO {self.reset_pin})")

            # 拉低复位引脚 1ms
            self.rst_gpio.off()  # 拉低
            time.sleep(0.001)

            # 拉高复位引脚并等待 40ms
            self.rst_gpio.on()  # 拉高
            time.sleep(0.040)

            if self.reg_debug:
                print("硬件复位完成")

            return True

        except Exception as e:
            print(f"硬件复位失败: {e}")
            return False

    def write_value(self, addr, value):
        """
        写入32位值到寄存器

        Args:
            addr: 寄存器地址
            value: 32位值

        Returns:
            bool: 成功返回 True, 失败返回 False
        """
        # 将32位值转换为4字节数据 (小端序)
        data = struct.pack("<I", value)
        return self.reg_write(addr, data)

    def read_value(self, addr):
        """
        从寄存器读取32位值

        Args:
            addr: 寄存器地址

        Returns:
            int: 32位值, 失败时返回 None
        """
        data = self.reg_read(addr, 4)
        if data and len(data) == 4:
            # 将4字节数据转换为32位值 (小端序)
            return struct.unpack("<I", data)[0]
        return None

    def reg_read(self, addr, size):
        """
        读取寄存器数据

        Args:
            addr: 寄存器地址 (16位)
            size: 读取数据大小

        Returns:
            bytes: 读取的数据，失败时返回 None
        """
        if not self.bus:
            print("错误:I2C 总线未初始化")
            return None

        if size > MAX_BUF_SIZE:
            print("错误：缓冲区溢出")
            return None

        try:
            # 构造读取命令
            tx_buf = bytearray(READ_CMD_SIZE)

            # 第一个字节：根据大小设置命令码 + 地址高4位
            tx_buf[0] = (0x20 if size > 4 else 0x00) | ((addr >> 8) & 0x0F)
            tx_buf[1] = addr & 0xFF  # 地址低8位
            tx_buf[2] = 0  # 填充字节
            tx_buf[3] = 0
            tx_buf[4] = 0
            tx_buf[5] = 0

            if self.reg_debug:
                if not (addr == 0x600 and size >= 12):
                    print(f">> [R] {addr:04X}h")

            # 执行 I2C 读取操作
            data = self._i2c_read(tx_buf, size + R_HEADER_SIZE_I2C)

            if data is None:
                return None

            # 跳过头部，返回实际数据
            return data[R_HEADER_SIZE_I2C:]

        except Exception as e:
            print(f"寄存器读取错误：{e}")
            return None

    def reg_write(self, addr, data):
        """
        写入寄存器数据

        Args:
            addr: 寄存器地址 (16位)
            data: 要写入的数据 (bytes 或 bytearray)

        Returns:
            bool: 成功返回 True, 失败返回 False
        """
        if not self.bus:
            print("错误: I2C 总线未初始化")
            return False

        if isinstance(data, (list, tuple)):
            data = bytes(data)
        elif isinstance(data, int):
            data = bytes([data])
        elif not isinstance(data, (bytes, bytearray)):
            print("错误：数据类型不支持")
            return False

        size = len(data)

        if size + W_HEADER_SIZE_I2C > MAX_BUF_SIZE:
            print("错误：缓冲区溢出")
            return False

        try:
            if self.reg_debug:
                print(f">> [W] {addr:04X}h")

            # 构造写入命令
            tx_buf = bytearray(W_HEADER_SIZE_I2C + size)

            # 第一个字节：根据大小设置命令码 + 地址高4位
            tx_buf[0] = (0x60 if size > 4 else 0x40) | ((addr >> 8) & 0x0F)
            tx_buf[1] = addr & 0xFF  # 地址低8位

            # 复制数据到缓冲区
            tx_buf[W_HEADER_SIZE_I2C:] = data

            # 执行 I2C 写入操作
            return self._i2c_write(tx_buf)

        except Exception as e:
            print(f"寄存器写入错误：{e}")
            return False

    def _i2c_read(self, tx_buf, rx_size):
        """
        I2C 读取操作（先写后读）

        Args:
            tx_buf: 发送缓冲区
            rx_size: 接收数据大小

        Returns:
            bytes: 接收到的数据，失败时返回 None
        """
        if not self.bus:
            print("错误: I2C 总线未初始化")
            return None

        try:
            # 创建 I2C 消息
            write_msg = i2c_msg.write(self.device_addr, tx_buf)
            read_msg = i2c_msg.read(self.device_addr, rx_size)

            # 执行 I2C 传输
            self.bus.i2c_rdwr(write_msg, read_msg)

            # 返回读取的数据
            return bytes(read_msg)

        except Exception as e:
            print(f"I2C 读取错误：{e}")
            return None

    def _i2c_write(self, tx_buf):
        """
        I2C 写入操作

        Args:
            tx_buf: 发送缓冲区

        Returns:
            bool: 成功返回 True, 失败返回 False
        """
        if not self.bus:
            print("错误: I2C 总线未初始化")
            return False

        try:
            # 创建 I2C 消息并执行传输
            write_msg = i2c_msg.write(self.device_addr, tx_buf)
            self.bus.i2c_rdwr(write_msg)
            return True

        except Exception as e:
            print(f"I2C 写入错误：{e}")
            return False

    def ic_test_unit(self, data, dfc_bus_test=True):
        """
        单元测试：写入数据后读取验证

        Args:
            data: 32位测试数据
            dfc_bus_test: 是否启用总线测试

        Returns:
            int: 成功返回 0, 失败返回错误码
        """
        if not dfc_bus_test:
            print("IC测试地址无效，跳过")
            return IC_TEST_ADDR_NOT_VALID

        # 写入测试数据
        if not self.write_value(BUS_TEST_REG, data):
            print(f"IC测试写入错误: {data:08X}")
            return -1

        # 读取数据进行验证
        data_rd = self.read_value(BUS_TEST_REG)
        if data_rd is None:
            print(f"IC测试读取错误: {data:08X}")
            return -1

        # 比较数据
        if data != data_rd:
            print(f"IC测试比较错误: 写入={data:08X}, 读取={data_rd:08X}")
            return -1

        return 0

    def ic_test(self, dfc_bus_test=True):
        """
        IC总线读写测试

        Args:
            dfc_bus_test: 是否启用总线测试

        Returns:
            int: 成功返回 0, 失败返回错误码
        """
        # 测试数据模式
        test_data = [
            0x5A5A5A5A,
            0xA5A5A5A5,
            0xF0F0F0F0,
            0x0F0F0F0F,
            0xFF00FF00,
            0x00FF00FF,
            0xFFFF0000,
            0x0000FFFF,
            0xFFFFFFFF,
            0x00000000,
        ]

        print("开始IC总线读写测试...")

        for i, data in enumerate(test_data):
            print(f"测试 {i + 1}/{len(test_data)}: {data:08X}")
            ret = self.ic_test_unit(data, dfc_bus_test)

            if ret == IC_TEST_ADDR_NOT_VALID or ret < 0:
                print(f"测试失败: {data:08X}")
                return ret

        print("IC总线读写测试完成")
        return 0

    def ic_boot_check(self):
        """
        检查芯片启动状态

        Returns:
            tuple: (bootmode, boot_status) - 启动状态和详细状态码
        """
        try:
            bootmode = 0
            rdata_crc = 0
            rdata_pass = 0xFFFFFFFF  # ~0
            rdata_ptr = 0xFFFFFFFF  # ~0
            err = 0

            # 读取 GDMA CRC 结果
            rdata_crc = self.read_value(GDMA_CRC_RESULT)
            if rdata_crc is None:
                print("读取 GDMA_CRC_RESULT 失败")
                return False, 0

            # 检查 CRC 是否匹配固定值
            if rdata_crc != CRC_FIXED_VALUE:
                err |= 1

            # 读取 GDMA CRC 通过状态
            rdata_pass = self.read_value(GDMA_CRC_PASS)
            if rdata_pass is None:
                print("读取 GDMA_CRC_PASS 失败")
                return False, 0

            # 检查 CRC 通过状态
            if not rdata_pass:
                err |= 1 << 1

            # 读取信息指针地址
            rdata_ptr = self.read_value(INFO_PTR_ADDR)
            if rdata_ptr is None:
                print("读取 INFO_PTR_ADDR 失败")
                return False, 0

            # 检查信息指针是否有效
            if not rdata_ptr:
                err |= 1 << 2

            # 如果有任何错误，打印错误信息
            if err:
                print(
                    f"启动状态错误: {err:02X}h (CRC:{rdata_crc:08X}h, "
                    f"PASS:{rdata_pass:08X}h, PTR:{rdata_ptr:08X}h)"
                )
                if self.reg_debug:
                    if err & 1:
                        print(
                            f"  - CRC 错误: 期望 {CRC_FIXED_VALUE:08X}, 实际 {rdata_crc:08X}"
                        )
                    if err & 2:
                        print(f"  - CRC 通过检查失败: {rdata_pass:08X}")
                    if err & 4:
                        print(f"  - 信息指针无效: {rdata_ptr:08X}")

            # 启动模式：所有检查都通过
            bootmode = not err

            return bootmode, bootmode

        except Exception as e:
            print(f"启动检查错误：{e}")
            return False, 0

    def ic_info(self):
        """
        读取并显示芯片信息

        Returns:
            int: 成功返回 0，失败返回错误码
        """
        if not self.bus:
            print("错误: I2C 总线未初始化")
            return -1

        try:
            # 读取版本信息
            version_data = self.reg_read(CHIP_INFO + tc_version, 4)
            if version_data:
                self.ic_info_data.version = SW42000Version(version_data)
            else:
                print("版本信息读取失败")
                return -1

            # 读取产品ID
            product_id_data = self.reg_read(CHIP_INFO + tc_product_id1, 12)
            if product_id_data:
                try:
                    # 尝试解码为字符串，移除空字符
                    self.ic_info_data.product_id = product_id_data.decode(
                        "ascii"
                    ).rstrip("\x00")
                except Exception as e:
                    print(f"产品ID解码失败: {e}")
                    # 如果解码失败，转换为十六进制字符串
                    self.ic_info_data.product_id = product_id_data.hex()
            else:
                print("产品ID读取失败")
                return -1

            # 读取PT信息
            pt_info_data = self.reg_read(PT_INFO + pt_info_channel, 24)
            if pt_info_data:
                self.ic_info_data.pt_info = SW42000PtInfo(pt_info_data)
            else:
                print("PT信息读取失败")
                return -1

            # 检查启动状态
            bootmode, _ = self.ic_boot_check()

            # 显示信息
            print("=" * 50)
            print("             Version Info")
            print("=" * 50)
            print(
                f"version: v{self.ic_info_data.version.major}.{self.ic_info_data.version.minor:02d}, "
                f"build: {self.ic_info_data.version.build}, "
                f"chip id: {self.ic_info_data.version.chip_id}, "
                f"protocol: {self.ic_info_data.version.protocol_ver}"
            )
            print(f"product id: {self.ic_info_data.product_id}")
            print(
                f"channel: {self.ic_info_data.pt_info.channel}, "
                f"chip_rev: {self.ic_info_data.pt_info.chip_rev}, "
                f"sensor_ver: {self.ic_info_data.pt_info.sensor_ver}, "
                f"fpc_ver: {self.ic_info_data.pt_info.fpc_ver}"
            )
            print(
                f"date: 20{self.ic_info_data.pt_info.pt_date_year:02d}."
                f"{self.ic_info_data.pt_info.pt_date_month:02d}."
                f"{self.ic_info_data.pt_info.pt_date_day:02d}, "
                f"time: {self.ic_info_data.pt_info.pt_time_hour:02d}:"
                f"{self.ic_info_data.pt_info.pt_time_min:02d}:"
                f"{self.ic_info_data.pt_info.pt_time_sec:02d}"
            )
            print(f"flash boot: {'BOOT pass' if bootmode else 'BOOT Fail'}")
            print("=" * 50)

            # 错误检查
            if not bootmode:
                print("错误: FW Boot失败，需要强制固件升级")
                return -1

            if (self.ic_info_data.version.chip_id != 10) or (
                self.ic_info_data.version.protocol_ver != 4
            ):
                print("错误: 固件处于异常状态，可能因为ESD或其他原因")
                return -2

            return 0

        except Exception as e:
            print(f"IC信息读取错误：{e}")
            return -1


# 便捷函数
def create_sw42000(bus_num=I2C_BUS, device_addr=I2C_ADDR, reset_pin=27):
    """创建 SW42000 实例"""
    return SW42000(bus_num, device_addr, reset_pin)


# 使用示例
if __name__ == "__main__":
    # 使用上下文管理器确保资源正确释放
    with create_sw42000() as touch:
        # 启用调试输出
        touch.set_debug(True)

        print("=== SW42000 触摸屏驱动测试 ===")

        touch.init()

        while True:
            try:
                time.sleep(1)
            except KeyboardInterrupt:
                break

        print("\n=== 测试完成 ===")
