#!/usr/bin/env python3

import RPi.GPIO as GPIO
import time
import smbus2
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

class GPIO26Tester:
    def __init__(self):
        self.bus = smbus2.SMBus(I2C_BUS)
        self.interrupt_count = 0
        self.last_interrupt_time = None
        
    def setup_gpio(self):
        """设置GPIO"""
        GPIO.setmode(GPIO.BCM)
        GPIO.setup(INT_PIN, GPIO.IN, pull_up_down=GPIO.PUD_UP)
        print(f"GPIO{INT_PIN}初始化完成，当前电平: {'高' if GPIO.input(INT_PIN) else '低'}")
        
    def read_register(self, register):
        """读取OPT3001寄存器"""
        data = self.bus.read_i2c_block_data(OPT3001_ADDR, register, 2)
        return (data[0] << 8) | data[1]
    
    def write_register(self, register, value):
        """写入OPT3001寄存器"""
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
        # 找到合适的指数
        exp = 0
        while lux_value > 0.01 * (2 ** exp) * 0xFFF and exp < 15:
            exp += 1
        
        # 计算尾数
        if exp < 15:
            mantissa = int(lux_value / (0.01 * (2 ** exp)))
            mantissa = min(mantissa, 0xFFF)  # 确保不超过12位
        else:
            mantissa = 0xFFF
            exp = 15
        
        return (exp << 12) | mantissa
    
    def configure_interrupt(self, low_threshold=100, high_threshold=1000):
        """配置OPT3001中断"""
        print(f"\n配置OPT3001中断阈值:")
        print(f"  低阈值: {low_threshold} lux")
        print(f"  高阈值: {high_threshold} lux")
        
        # 计算阈值寄存器值
        low_value = self.calculate_threshold_register(low_threshold)
        high_value = self.calculate_threshold_register(high_threshold)
        
        print(f"  低阈值寄存器: 0x{low_value:04X}")
        print(f"  高阈值寄存器: 0x{high_value:04X}")
        
        # 写入阈值
        self.write_register(REG_LOW_LIMIT, low_value)
        self.write_register(REG_HIGH_LIMIT, high_value)
        
        # 验证写入
        low_read = self.read_register(REG_LOW_LIMIT)
        high_read = self.read_register(REG_HIGH_LIMIT)
        print(f"  验证低阈值: 0x{low_read:04X}")
        print(f"  验证高阈值: 0x{high_read:04X}")
        
        # 配置为连续模式，启用中断
        # 位[15:12]: RN=1100 (自动满量程)
        # 位[11]: CT=1 (连续转换)
        # 位[10:9]: M=11 (连续转换模式)
        # 位[4]: L=1 (锁存模式)
        # 位[1:0]: FC=00 (故障计数=1)
        config = 0xCE10  # 1100 1110 0001 0000
        self.write_register(REG_CONFIG, config)
        
        # 验证配置
        config_read = self.read_register(REG_CONFIG)
        print(f"  配置寄存器: 0x{config_read:04X}")
        
        print("中断配置完成")
    
    def interrupt_callback(self, channel):
        """中断回调函数"""
        self.interrupt_count += 1
        current_time = datetime.now()
        
        # 读取当前状态
        config = self.read_register(REG_CONFIG)
        lux = self.read_lux()
        
        print(f"\n[{current_time.strftime('%H:%M:%S.%f')[:-3]}] 中断触发 #{self.interrupt_count}")
        print(f"  GPIO{INT_PIN}电平: {'低' if GPIO.input(INT_PIN) == 0 else '高'}")
        print(f"  当前光照度: {lux:.1f} lux")
        print(f"  配置寄存器: 0x{config:04X}")
        
        # 检查标志位
        if config & 0x0080:  # CRF (转换就绪标志)
            print("  标志: 转换就绪")
        if config & 0x0020:  # FL (低限标志)
            print("  标志: 光照度低于低阈值")
        if config & 0x0040:  # FH (高限标志)
            print("  标志: 光照度高于高阈值")
        
        # 清除中断（重新读取结果寄存器）
        self.read_register(REG_RESULT)
        
        if self.last_interrupt_time:
            interval = (current_time - self.last_interrupt_time).total_seconds()
            print(f"  距上次中断: {interval:.3f}秒")
        
        self.last_interrupt_time = current_time
    
    def monitor_gpio_level(self):
        """实时监测GPIO电平"""
        print("\n开始监测GPIO26电平变化...")
        print("按Ctrl+C退出\n")
        
        last_state = GPIO.input(INT_PIN)
        print(f"初始电平: GPIO{INT_PIN} = {'高' if last_state else '低'}")
        
        sample_count = 0
        try:
            while True:
                current_state = GPIO.input(INT_PIN)
                
                # 检测电平变化
                if current_state != last_state:
                    timestamp = datetime.now().strftime('%H:%M:%S.%f')[:-3]
                    print(f"[{timestamp}] 电平变化: {'低->高' if current_state else '高->低'}")
                    
                    # 如果是低电平，读取光照度和配置
                    if current_state == 0:
                        try:
                            lux = self.read_lux()
                            config = self.read_register(REG_CONFIG)
                            print(f"  当前光照度: {lux:.1f} lux")
                            print(f"  配置寄存器: 0x{config:04X}")
                        except Exception as e:
                            print(f"  读取失败: {e}")
                    
                    last_state = current_state
                
                # 每秒显示一次状态
                sample_count += 1
                if sample_count >= 100:  # 10ms * 100 = 1秒
                    sample_count = 0
                    print(f"\r状态: GPIO{INT_PIN}={'高' if current_state else '低'}, ", end='', flush=True)
                    try:
                        lux = self.read_lux()
                        print(f"光照度: {lux:6.1f} lux", end='', flush=True)
                    except:
                        pass
                
                time.sleep(0.01)  # 10ms采样周期
                
        except KeyboardInterrupt:
            print("\n监测结束")
    
    def test_interrupt_mode(self):
        """测试中断模式"""
        print("\n=== OPT3001中断模式测试 ===")
        
        # 先读取当前状态
        try:
            current_lux = self.read_lux()
            print(f"当前光照度: {current_lux:.1f} lux")
        except Exception as e:
            print(f"读取当前状态失败: {e}")
            current_lux = 100
        
        # 让用户选择如何设置阈值
        print("\n选择阈值设置方式:")
        print("1. 自动设置（基于当前光照度）")
        print("2. 手动输入阈值")
        print("3. 使用默认值（低:50 lux, 高:500 lux）")
        
        choice = input("请选择 (1-3): ")
        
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
            
        elif choice == '2':
            # 手动输入
            print("\n请输入阈值（范围: 0.01 - 83865 lux）")
            try:
                low_input = input("低阈值 (lux): ")
                low_threshold = float(low_input)
                
                high_input = input("高阈值 (lux): ")
                high_threshold = float(high_input)
                
                # 验证输入
                if low_threshold < 0.01:
                    low_threshold = 0.01
                if high_threshold > 83865:
                    high_threshold = 83865
                if low_threshold >= high_threshold:
                    print("错误：低阈值必须小于高阈值")
                    low_threshold = 50
                    high_threshold = 500
                    
            except ValueError:
                print("输入无效，使用默认值")
                low_threshold = 50
                high_threshold = 500
        else:
            # 默认值
            low_threshold = 50
            high_threshold = 500
            print(f"\n使用默认阈值：")
            print(f"  低阈值: {low_threshold} lux")
            print(f"  高阈值: {high_threshold} lux")
        
        # 配置中断
        self.configure_interrupt(low_threshold=low_threshold, high_threshold=high_threshold)
        
        # 添加中断检测
        try:
            GPIO.remove_event_detect(INT_PIN)  # 先清除之前的设置
        except:
            pass
            
        GPIO.add_event_detect(INT_PIN, GPIO.BOTH,  # 检测双边沿
                             callback=self.interrupt_callback, 
                             bouncetime=50)  # 减少消抖时间
        
        print("\n开始监测中断...")
        print("提示：")
        print(f"  - 遮挡传感器使光照度低于{low_threshold:.1f} lux触发低阈值中断")
        print(f"  - 用手电筒照射使光照度高于{high_threshold:.1f} lux触发高阈值中断")
        print("  - 按Ctrl+C退出\n")
        
        try:
            while True:
                # 定期显示当前状态
                lux = self.read_lux()
                gpio_level = GPIO.input(INT_PIN)
                config = self.read_register(REG_CONFIG)
                
                status_str = f"\r当前: {lux:6.1f} lux, GPIO{INT_PIN}={'高' if gpio_level else '低'}"
                
                # 检查标志位
                if config & 0x0020:
                    status_str += " [低限]"
                if config & 0x0040:
                    status_str += " [高限]"
                
                # 显示阈值范围
                status_str += f" (阈值: {low_threshold:.1f}-{high_threshold:.1f})"
                
                print(status_str + "    ", end='', flush=True)
                time.sleep(0.5)
                
        except KeyboardInterrupt:
            print("\n\n测试结束")
            print(f"总共触发中断: {self.interrupt_count}次")
    
    def run_all_tests(self):
        """运行所有测试"""
        print("=== GPIO26 & OPT3001中断测试 ===\n")
        
        # 初始化
        self.setup_gpio()
        
        # 检查OPT3001连接
        try:
            device_id = self.read_register(0x7F)
            mfr_id = self.read_register(0x7E)
            print(f"OPT3001设备ID: 0x{device_id:04X}")
            print(f"制造商ID: 0x{mfr_id:04X}")
            
            # 初始化为连续模式
            self.write_register(REG_CONFIG, CONFIG_CONT_MODE)
            time.sleep(0.1)
            
            current_lux = self.read_lux()
            print(f"当前光照度: {current_lux:.1f} lux")
            
        except Exception as e:
            print(f"错误：无法访问OPT3001 - {e}")
            print("请检查：")
            print("1. I2C是否已启用")
            print("2. 设备地址是否正确（默认0x44）")
            print("3. 接线是否正确")
            return
        
        while True:
            print("\n选择测试模式:")
            print("1. 监测GPIO26电平变化")
            print("2. 测试OPT3001中断功能")
            print("3. 退出")
            
            choice = input("\n请选择 (1-3): ")
            
            if choice == '1':
                self.monitor_gpio_level()
            elif choice == '2':
                self.test_interrupt_mode()
            elif choice == '3':
                break
            else:
                print("无效选择")
    
    def cleanup(self):
        """清理资源"""
        try:
            GPIO.cleanup()
            self.bus.close()
        except:
            pass

if __name__ == "__main__":
    try:
        tester = GPIO26Tester()
        tester.run_all_tests()
    except Exception as e:
        print(f"\n发生错误: {e}")
        import traceback
        traceback.print_exc()
    finally:
        try:
            tester.cleanup()
            print("\n资源已清理")
        except:
            pass