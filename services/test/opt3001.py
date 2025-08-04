#!/usr/bin/env python3
import smbus2
import time
import RPi.GPIO as GPIO
from datetime import datetime

# GPIO配置
INT_PIN = 26  # OPT3001的中断引脚连接到GPIO26

# OPT3001 I2C配置
I2C_BUS = 1
OPT3001_ADDR = 0x44

# OPT3001寄存器
REG_RESULT = 0x00
REG_CONFIG = 0x01
REG_LOW_LIMIT = 0x02
REG_HIGH_LIMIT = 0x03

# 配置值
CONFIG_CONT_MODE = 0xC610  # 连续模式，自动范围
CONFIG_INT_MODE = 0xCE10   # 连续模式，中断使能，锁存

class GPIO26Tester:
    def __init__(self):
        self.bus = smbus2.SMBus(I2C_BUS)
        self.interrupt_count = 0
        
    def setup_gpio(self):
        """设置GPIO中断检测"""
        GPIO.setmode(GPIO.BCM)
        GPIO.setup(INT_PIN, GPIO.IN, pull_up_down=GPIO.PUD_UP)
        GPIO.add_event_detect(INT_PIN, GPIO.FALLING, 
                             callback=self.interrupt_callback, 
                             bouncetime=100)
        print(f"GPIO{INT_PIN}中断配置完成（下降沿触发）")
        
    def read_register(self, register):
        """读取16位寄存器"""
        data = self.bus.read_i2c_block_data(OPT3001_ADDR, register, 2)
        return (data[0] << 8) | data[1]
    
    def write_register(self, register, value):
        """写入16位寄存器"""
        data = [(value >> 8) & 0xFF, value & 0xFF]
        self.bus.write_i2c_block_data(OPT3001_ADDR, register, data)
    
    def read_lux(self):
        """读取光照度"""
        raw = self.read_register(REG_RESULT)
        exponent = (raw & 0xF000) >> 12
        mantissa = raw & 0x0FFF
        lux = 0.01 * (2 ** exponent) * mantissa
        return lux
    
    def calculate_threshold_register(self, lux_value):
        """计算阈值寄存器值"""
        exp = 0
        while lux_value > 0.01 * (2 ** exp) * 0xFFF and exp < 15:
            exp += 1
        
        mantissa = int(lux_value / (0.01 * (2 ** exp)))
        mantissa = min(mantissa, 0xFFF)
        
        return (exp << 12) | mantissa
    
    def interrupt_callback(self, channel):
        """中断回调函数"""
        self.interrupt_count += 1
        timestamp = datetime.now().strftime("%H:%M:%S.%f")[:-3]
        
        # 读取结果寄存器（清除中断）
        result = self.read_register(REG_RESULT)
        config = self.read_register(REG_CONFIG)
        
        # 从结果寄存器计算光照度
        exponent = (result & 0xF000) >> 12
        mantissa = result & 0x0FFF
        lux = 0.01 * (2 ** exponent) * mantissa
        
        # 检查中断类型
        if config & 0x0020:  # FL: 低限标志
            print(f"[{timestamp}] 中断 #{self.interrupt_count}: 光照度低于阈值 - {lux:.1f} lux")
        elif config & 0x0040:  # FH: 高限标志
            print(f"[{timestamp}] 中断 #{self.interrupt_count}: 光照度高于阈值 - {lux:.1f} lux")
        else:
            print(f"[{timestamp}] 中断 #{self.interrupt_count}: 光照度 = {lux:.1f} lux")
        
        # 重新配置中断模式（清除中断标志）
        self.write_register(REG_CONFIG, CONFIG_INT_MODE)
    
    def test_interrupt(self):
        """测试中断功能"""
        print("\n=== OPT3001 中断测试 ===")
        
        # 先配置为连续模式读取当前值
        self.write_register(REG_CONFIG, CONFIG_CONT_MODE)
        time.sleep(0.5)
        
        # 读取当前光照度
        current_lux = self.read_lux()
        print(f"\n当前光照度: {current_lux:.1f} lux")
        
        # 设置阈值
        print("\n请选择阈值设置方式：")
        print("1. 自动设置（基于当前值）")
        print("2. 手动输入阈值")
        
        choice = input("\n请选择 (1/2): ")
        
        if choice == '1':
            # 自动设置 - 修复版
            if current_lux < 20:
                # 极暗环境特殊处理
                low_threshold = max(0.01, current_lux * 0.5)
                high_threshold = max(current_lux * 3, 50.0)  # 至少50 lux
            else:
                low_threshold = max(10, current_lux * 0.5)
                high_threshold = current_lux * 2
            
            # 确保高阈值大于低阈值
            if high_threshold <= low_threshold:
                high_threshold = low_threshold + 10.0
            
            # 限制最大值
            high_threshold = min(10000, high_threshold)
            
            print(f"\n自动设置阈值：")
            print(f"  低阈值: {low_threshold:.1f} lux")
            print(f"  高阈值: {high_threshold:.1f} lux")
            
        else:
            # 手动输入
            low_threshold = float(input("\n请输入低阈值 (lux): "))
            high_threshold = float(input("请输入高阈值 (lux): "))
            
            # 验证输入
            if high_threshold <= low_threshold:
                print("错误：高阈值必须大于低阈值")
                high_threshold = low_threshold + 10.0
                print(f"自动调整高阈值为: {high_threshold:.1f} lux")
        
        # 设置阈值
        low_value = self.calculate_threshold_register(low_threshold)
        high_value = self.calculate_threshold_register(high_threshold)
        
        self.write_register(REG_LOW_LIMIT, low_value)
        self.write_register(REG_HIGH_LIMIT, high_value)
        
        print(f"\n阈值已设置：")
        print(f"  低阈值寄存器: 0x{low_value:04X}")
        print(f"  高阈值寄存器: 0x{high_value:04X}")
        
        # 配置为中断模式
        self.write_register(REG_CONFIG, CONFIG_INT_MODE)
        print("\n已配置为中断模式")
        
        # 设置GPIO中断
        self.setup_gpio()
        
        print("\n监听中断中... 按Ctrl+C退出")
        print("提示：改变光照强度以触发中断")
        
        try:
            while True:
                # 定期读取光照度（不影响中断）
                time.sleep(5)
                lux = self.read_lux()
                print(f"\n[状态] 当前光照度: {lux:.1f} lux (范围: {low_threshold:.1f} - {high_threshold:.1f})")
                
                # 动态调整阈值（可选）
                if lux < low_threshold * 0.5 or lux > high_threshold * 2:
                    print("[提示] 光照度远离阈值范围，建议重新设置阈值")
                
        except KeyboardInterrupt:
            print(f"\n\n测试结束，共触发 {self.interrupt_count} 次中断")
    
    def monitor_realtime(self):
        """实时监控光照度"""
        print("\n=== 实时光照度监控 ===")
        
        # 配置为连续模式
        self.write_register(REG_CONFIG, CONFIG_CONT_MODE)
        
        print("监控中... 按Ctrl+C退出\n")
        
        try:
            while True:
                lux = self.read_lux()
                timestamp = datetime.now().strftime("%H:%M:%S")
                
                # 创建光照度条形图
                bar_length = 50
                normalized = min(lux / 1000, 1.0)  # 1000 lux为满刻度
                filled = int(bar_length * normalized)
                bar = '█' * filled + '░' * (bar_length - filled)
                
                print(f"\r[{timestamp}] {lux:7.1f} lux |{bar}|", end='', flush=True)
                
                time.sleep(0.5)
                
        except KeyboardInterrupt:
            print("\n\n监控结束")
    
    def close(self):
        """清理资源"""
        GPIO.cleanup()
        self.bus.close()

def main():
    tester = GPIO26Tester()
    
    print("OPT3001 GPIO26中断测试工具")
    print("===========================")
    
    while True:
        print("\n请选择功能：")
        print("1. 测试中断功能")
        print("2. 实时监控光照度")
        print("3. 退出")
        
        choice = input("\n请选择 (1-3): ")
        
        if choice == '1':
            tester.test_interrupt()
        elif choice == '2':
            tester.monitor_realtime()
        elif choice == '3':
            break
        else:
            print("无效选择")
    
    tester.close()
    print("程序已退出")

if __name__ == "__main__":
    main()