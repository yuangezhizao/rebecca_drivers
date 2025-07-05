import fcntl
import struct
import time
from smbus2 import SMBus, i2c_msg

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


class SW42000:
    """SW42000 触摸屏驱动 Python 实现"""

    def __init__(self, bus_num=I2C_BUS, device_addr=I2C_ADDR):
        self.bus_num = bus_num
        self.device_addr = device_addr
        self.bus = None
        self.reg_debug = False  # 调试输出开关

    def __enter__(self):
        self.bus = SMBus(self.bus_num)
        return self

    def __exit__(self, exc_type, exc_val, exc_tb):
        if self.bus:
            self.bus.close()

    def set_debug(self, debug=True):
        """设置调试输出"""
        self.reg_debug = debug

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


# 便捷函数
def create_sw42000(bus_num=I2C_BUS, device_addr=I2C_ADDR):
    """创建 SW42000 实例"""
    return SW42000(bus_num, device_addr)


# 使用示例
if __name__ == "__main__":
    # 使用上下文管理器确保资源正确释放
    with create_sw42000() as touch:
        # 启用调试输出
        touch.set_debug(True)

        print("=== SW42000 触摸屏驱动测试 ===")

        # 示例3：总线读写测试
        print("\n3. 总线读写测试...")
        ic_test_result = touch.ic_test(dfc_bus_test=True)
        if ic_test_result == 0:
            print("总线测试通过")
        elif ic_test_result == IC_TEST_ADDR_NOT_VALID:
            print("总线测试地址无效")
        else:
            print(f"总线测试失败，错误码: {ic_test_result}")
