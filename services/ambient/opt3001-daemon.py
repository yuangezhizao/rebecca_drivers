#!/usr/bin/env python3

import smbus2
import time
import logging
import sys
import threading
from pathlib import Path
from collections import deque
import math
import RPi.GPIO as GPIO

class OPT3001_I2C:
    """直接通过I2C访问OPT3001"""
    
    # OPT3001寄存器
    REG_RESULT = 0x00
    REG_CONFIG = 0x01
    REG_LOW_LIMIT = 0x02
    REG_HIGH_LIMIT = 0x03
    REG_MANUFACTURER_ID = 0x7E
    REG_DEVICE_ID = 0x7F
    
    # 配置值
    CONFIG_CONT_MODE = 0xC610     # 连续模式，无中断
    CONFIG_INT_MODE = 0xCE10      # 连续模式，中断使能，锁存
    
    def __init__(self, bus_number=1, address=0x44):
        self.bus = smbus2.SMBus(bus_number)
        self.address = address
    
    def read_register(self, register):
        """读取16位寄存器"""
        data = self.bus.read_i2c_block_data(self.address, register, 2)
        return (data[0] << 8) | data[1]
    
    def write_register(self, register, value):
        """写入16位寄存器"""
        data = [(value >> 8) & 0xFF, value & 0xFF]
        self.bus.write_i2c_block_data(self.address, register, data)
    
    def configure_continuous(self):
        """配置为连续测量模式（无中断）"""
        self.write_register(self.REG_CONFIG, self.CONFIG_CONT_MODE)
        time.sleep(0.1)
    
    def configure_interrupt(self):
        """配置为中断模式"""
        self.write_register(self.REG_CONFIG, self.CONFIG_INT_MODE)
        time.sleep(0.1)
    
    def read_lux(self):
        """读取光照度值"""
        raw = self.read_register(self.REG_RESULT)
        
        # 提取指数和尾数
        exponent = (raw & 0xF000) >> 12
        mantissa = raw & 0x0FFF
        
        # 计算lux值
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
    
    def set_thresholds(self, low_lux, high_lux):
        """设置中断阈值"""
        low_value = self.calculate_threshold_register(low_lux)
        high_value = self.calculate_threshold_register(high_lux)
        
        self.write_register(self.REG_LOW_LIMIT, low_value)
        self.write_register(self.REG_HIGH_LIMIT, high_value)
        
        logging.info(f"设置中断阈值: {low_lux:.1f} - {high_lux:.1f} lux")

class InterruptBrightnessController:
    def __init__(self):
        self.opt3001 = OPT3001_I2C()
        self.backlight_path = Path("/sys/class/backlight/")
        self.backlight_device = None
        
        # GPIO配置
        self.INT_PIN = 26
        
        # 亮度映射参数
        self.min_lux = 10
        self.max_lux = 10000
        self.min_brightness = 10
        self.max_brightness = 100
        
        # 阈值设置因子（当光照变化超过30%时触发中断）
        self.threshold_factor = 0.3
        
        # 平滑过渡参数
        self.current_brightness = 50.0
        self.target_brightness = 50.0
        self.transition_time = 2.0
        self.transition_fps = 60
        self.transition_delay = 1.0 / self.transition_fps
        self.transition_start_time = None
        self.transition_start_brightness = None
        
        # 光照度平滑处理
        self.lux_history = deque(maxlen=10)
        self.smoothed_lux = None
        
        # 死区设置
        self.brightness_deadzone = 0.5
        
        # 线程控制
        self.running = True
        self.brightness_lock = threading.Lock()
        self.transition_thread = None
        
        # 亮度缓存
        self.last_written_brightness = None
        
        # 中断统计
        self.interrupt_count = 0
        self.last_interrupt_time = None
        
        # 添加阈值更新相关变量
        self.last_threshold_update_time = 0
        self.threshold_update_interval = 5  # 5秒更新一次阈值
    
    def setup_gpio(self):
        """设置GPIO中断"""
        GPIO.setmode(GPIO.BCM)
        GPIO.setup(self.INT_PIN, GPIO.IN, pull_up_down=GPIO.PUD_UP)
        
        # 添加中断检测（下降沿）
        GPIO.add_event_detect(self.INT_PIN, GPIO.FALLING, 
                             callback=self.interrupt_callback, 
                             bouncetime=100)  # 100ms防抖
        
        logging.info(f"GPIO{self.INT_PIN}中断配置完成")
    
    def interrupt_callback(self, channel):
        """GPIO中断回调函数 - 改进版"""
        current_time = time.time()
        
        # 防抖：忽略过于频繁的中断
        if self.last_interrupt_time and (current_time - self.last_interrupt_time) < 0.05:
            return
        
        self.last_interrupt_time = current_time
        self.interrupt_count += 1
        
        try:
            # 先读取结果寄存器清除中断
            result = self.opt3001.read_register(OPT3001_I2C.REG_RESULT)
            
            # 读取配置寄存器
            config = self.opt3001.read_register(OPT3001_I2C.REG_CONFIG)
            
            # 从结果寄存器计算光照度
            exponent = (result & 0xF000) >> 12
            mantissa = result & 0x0FFF
            lux = 0.01 * (2 ** exponent) * mantissa
            
            logging.debug(f"中断 #{self.interrupt_count}: 光照度={lux:.1f} lux, 配置=0x{config:04X}")
            
            # 更新平滑值
            smoothed = self.smooth_lux(lux)
            self.saved_smoothed_lux = smoothed
            
            # 计算新的目标亮度
            new_target = self.calculate_brightness(smoothed)
            
            # 更新目标亮度
            with self.brightness_lock:
                if abs(new_target - self.target_brightness) > self.brightness_deadzone:
                    self.target_brightness = new_target
                    self.transition_start_time = None
                    logging.info(f"光照度: {lux:.1f} lux (平滑: {smoothed:.1f}), 目标亮度: {new_target:.1f}%")
            
            # 基于新的光照度重新配置阈值
            self.configure_thresholds(smoothed)
            
            # 更新阈值更新时间
            self.last_threshold_update_time = current_time
            
            # 如果有中断标志，重新配置中断模式
            if config & 0x0060:  # FL或FH标志
                self.opt3001.configure_interrupt()
            
        except Exception as e:
            logging.error(f"处理中断时出错: {e}")
    
    def configure_continuous(self):
        """配置为连续测量模式（无中断）"""
        self.write_register(self.REG_CONFIG, self.CONFIG_CONT_MODE)
        time.sleep(0.1)
    
    def configure_interrupt(self):
        """配置为中断模式"""
        self.write_register(self.REG_CONFIG, self.CONFIG_INT_MODE)
        time.sleep(0.1)
    
    def read_lux(self):
        """读取光照度值"""
        raw = self.read_register(self.REG_RESULT)
        
        # 提取指数和尾数
        exponent = (raw & 0xF000) >> 12
        mantissa = raw & 0x0FFF
        
        # 计算lux值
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
    
    def set_thresholds(self, low_lux, high_lux):
        """设置中断阈值"""
        low_value = self.calculate_threshold_register(low_lux)
        high_value = self.calculate_threshold_register(high_lux)
        
        self.write_register(self.REG_LOW_LIMIT, low_value)
        self.write_register(self.REG_HIGH_LIMIT, high_value)
        
        logging.info(f"设置中断阈值: {low_lux:.1f} - {high_lux:.1f} lux")

    def configure_thresholds(self, current_lux):
        """基于当前光照度配置中断阈值 - 动态版本"""
        # 根据光照度范围动态调整因子
        if current_lux < 20:
            factor = 0.6  # 极暗环境，更大的触发范围
        elif current_lux < 50:
            factor = 0.5  # 暗环境
        elif current_lux < 200:
            factor = 0.4  # 较暗环境
        elif current_lux < 1000:
            factor = 0.3  # 正常环境
        else:
            factor = 0.25  # 明亮环境，更精细的控制
        
        # 计算初始阈值
        low_threshold = current_lux * (1 - factor)
        high_threshold = current_lux * (1 + factor)
        
        # 确保最小阈值范围，防止在极暗环境下阈值设置错误
        if current_lux < 20:
            # 在极暗环境下，确保有合理的阈值范围
            low_threshold = max(0.01, current_lux * 0.4)
            high_threshold = max(current_lux * 3, 50.0)
        elif current_lux < 100:
            # 在较暗环境下，确保有足够的阈值范围
            min_range = 50.0
            if high_threshold - low_threshold < min_range:
                high_threshold = current_lux + min_range / 2
                low_threshold = max(0.01, current_lux - min_range / 2)
        
        # 最终验证：确保高阈值大于低阈值
        if high_threshold <= low_threshold:
            high_threshold = low_threshold + 10.0
        
        # 限制范围
        low_threshold = max(0.01, low_threshold)
        high_threshold = min(83865.0, high_threshold)
        
        # 设置阈值
        self.opt3001.set_thresholds(low_threshold, high_threshold)
        logging.info(f"设置中断阈值: {low_threshold:.1f} - {high_threshold:.1f} lux (当前: {current_lux:.1f} lux, 因子: {factor*100:.1f}%)")

    def find_backlight(self):
        """查找背光设备 - 只绑定DSI屏幕"""
        found = False
        
        for device in self.backlight_path.iterdir():
            if device.is_dir():
                # 只使用包含'dsi'的设备，跳过fb_st7789v
                if 'dsi' in device.name.lower():
                    self.backlight_device = device
                    logging.info(f"找到DSI背光设备: {device}")
                    found = True
                    break  # 找到DSI设备就停止
        
        if not found:
            # 如果没找到DSI设备，列出所有可用设备供调试
            logging.error("未找到DSI背光设备")
            logging.info("可用的背光设备:")
            for device in self.backlight_path.iterdir():
                if device.is_dir():
                    logging.info(f"  - {device.name}")
        
        return found
    
    def get_max_brightness(self):
        """获取最大亮度值"""
        try:
            max_brightness_file = self.backlight_device / "max_brightness"
            with open(max_brightness_file, 'r') as f:
                return int(f.read().strip())
        except Exception as e:
            logging.error(f"获取最大亮度失败: {e}")
            return 255
    
    def get_current_brightness_percent(self):
        """获取当前亮度百分比"""
        try:
            brightness_file = self.backlight_device / "brightness"
            max_brightness = self.get_max_brightness()
            with open(brightness_file, 'r') as f:
                current = int(f.read().strip())
                return current * 100.0 / max_brightness
        except:
            return 50.0
    
    def set_brightness_immediate(self, brightness_percent):
        """立即设置屏幕亮度（百分比）"""
        try:
            max_brightness = self.get_max_brightness()
            brightness_value = int(round(max_brightness * brightness_percent / 100.0))
            brightness_value = max(0, min(brightness_value, max_brightness))
            
            # 只在值真正改变时才写入
            if brightness_value != self.last_written_brightness:
                brightness_file = self.backlight_device / "brightness"
                with open(brightness_file, 'w') as f:
                    f.write(str(brightness_value))
                self.last_written_brightness = brightness_value
            
            return True
        except Exception as e:
            logging.error(f"设置亮度失败: {e}")
            return False
    
    def ease_in_out_sine(self, t):
        """正弦缓动函数"""
        return -(math.cos(math.pi * t) - 1) / 2
    
    def smooth_transition_worker(self):
        """平滑过渡线程"""
        while self.running:
            with self.brightness_lock:
                # 检查是否需要开始新的过渡
                if abs(self.target_brightness - self.current_brightness) > self.brightness_deadzone:
                    if self.transition_start_time is None:
                        self.transition_start_time = time.time()
                        self.transition_start_brightness = self.current_brightness
                        logging.debug(f"开始过渡: {self.current_brightness:.2f}% -> {self.target_brightness:.2f}%")
                
                # 执行过渡
                if self.transition_start_time is not None:
                    elapsed = time.time() - self.transition_start_time
                    progress = min(elapsed / self.transition_time, 1.0)
                    
                    # 使用缓动函数
                    eased_progress = self.ease_in_out_sine(progress)
                    
                    # 计算当前亮度
                    self.current_brightness = self.transition_start_brightness + \
                        (self.target_brightness - self.transition_start_brightness) * eased_progress
                    
                    # 设置亮度
                    self.set_brightness_immediate(self.current_brightness)
                    
                    # 检查是否完成过渡
                    if progress >= 1.0:
                        self.current_brightness = self.target_brightness
                        self.transition_start_time = None
                        self.transition_start_brightness = None
                        logging.debug(f"过渡完成: {self.current_brightness:.2f}%")
            
            time.sleep(self.transition_delay)
    
    def calculate_brightness(self, lux):
        """根据光照度计算屏幕亮度"""
        if lux <= self.min_lux:
            return float(self.min_brightness)
        elif lux >= self.max_lux:
            return float(self.max_brightness)
        else:
            # 对数曲线映射
            log_lux = math.log10(lux)
            log_min = math.log10(self.min_lux)
            log_max = math.log10(self.max_lux)
            
            normalized = (log_lux - log_min) / (log_max - log_min)
            curved = 1 / (1 + math.exp(-6 * (normalized - 0.5)))
            
            brightness = self.min_brightness + (self.max_brightness - self.min_brightness) * curved
            
            return float(brightness)
    
    def smooth_lux(self, new_lux):
        """对光照度进行平滑处理"""
        self.lux_history.append(new_lux)
        
        if len(self.lux_history) == 0:
            return new_lux
        
        # 使用加权平均
        weights = [math.exp(-i * 0.3) for i in range(len(self.lux_history))]
        weights.reverse()  # 最新的值权重最高
        
        weighted_sum = sum(lux * weight for lux, weight in zip(self.lux_history, weights))
        weight_total = sum(weights)
        
        self.smoothed_lux = weighted_sum / weight_total
        return self.smoothed_lux
    
    def run(self):
        """主循环"""
        if not self.find_backlight():
            logging.error("未找到背光设备")
            return 1
        
        # 设置GPIO
        self.setup_gpio()
        
        # 初始化OPT3001
        try:
            # 先读取设备信息
            device_id = self.opt3001.read_register(OPT3001_I2C.REG_DEVICE_ID)
            logging.info(f"OPT3001设备ID: 0x{device_id:04X}")
            
            # 配置为连续模式读取初始值
            self.opt3001.configure_continuous()
            time.sleep(0.2)  # 等待一次转换
            
            # 读取初始光照度
            initial_lux = self.opt3001.read_lux()
            self.smoothed_lux = initial_lux
            logging.info(f"初始光照度: {initial_lux:.1f} lux")
            
            # 根据初始光照度立即设置屏幕亮度
            initial_brightness = self.calculate_brightness(initial_lux)
            logging.info(f"根据光照度设置初始亮度: {initial_brightness:.1f}%")
            
            # 直接设置亮度，不需要过渡
            self.current_brightness = initial_brightness
            self.target_brightness = initial_brightness
            self.set_brightness_immediate(initial_brightness)
            
            # 设置初始阈值
            self.configure_thresholds(initial_lux)
            
            # 配置为中断模式
            self.opt3001.configure_interrupt()
            
        except Exception as e:
            logging.error(f"初始化OPT3001失败: {e}")
            return 1
        
        # 启动平滑过渡线程
        self.transition_thread = threading.Thread(target=self.smooth_transition_worker)
        self.transition_thread.daemon = True
        self.transition_thread.start()
        
        logging.info("OPT3001 中断驱动亮度控制服务已启动")
        logging.info(f"等待GPIO{self.INT_PIN}中断...")
        
        # 添加定期检查相关变量
        self.last_check_time = time.time()
        self.check_interval = 5  # 5秒检查一次
        self.saved_smoothed_lux = initial_lux
        
        # 主线程循环
        try:
            while self.running:
                time.sleep(0.5)  # 短暂睡眠
                
                # 定期检查
                self.periodic_check()
                
                # 状态监控
                if self.interrupt_count > 0 and self.interrupt_count % 10 == 0:
                    logging.debug(f"已处理 {self.interrupt_count} 次中断")
                
        except KeyboardInterrupt:
            logging.info("收到退出信号")
            self.running = False
        
        # 清理GPIO
        GPIO.cleanup()
        
        # 等待过渡线程结束
        if self.transition_thread:
            self.transition_thread.join(timeout=2)
        
        return 0

    def periodic_check(self):
        """定期检查光照度和更新阈值"""
        current_time = time.time()
        
        # 定期检查光照度变化
        if current_time - self.last_check_time >= self.check_interval:
            self.last_check_time = current_time
            
            try:
                # 主动读取光照度
                lux = self.opt3001.read_lux()
                smoothed = self.smooth_lux(lux)
                
                # 检查是否有显著变化
                if self.saved_smoothed_lux is not None:
                    change_ratio = abs(smoothed - self.saved_smoothed_lux) / self.saved_smoothed_lux
                    if change_ratio > 0.5:  # 变化超过50%
                        logging.info(f"定期检查发现光照度显著变化: {self.saved_smoothed_lux:.1f} -> {smoothed:.1f} lux")
                        
                        # 更新状态
                        self.saved_smoothed_lux = smoothed
                        new_target = self.calculate_brightness(smoothed)
                        
                        with self.brightness_lock:
                            if abs(new_target - self.target_brightness) > self.brightness_deadzone:
                                self.target_brightness = new_target
                                self.transition_start_time = None
                                logging.info(f"更新目标亮度: {new_target:.1f}%")
                    
                    # 重新配置阈值
                    self.configure_thresholds(smoothed)
                    self.last_threshold_update_time = current_time
                    
                    # 清除可能的锁存中断
                    self.opt3001.read_register(OPT3001_I2C.REG_RESULT)
                    self.opt3001.configure_interrupt()
                else:
                    self.saved_smoothed_lux = smoothed
                    
            except Exception as e:
                logging.error(f"定期检查时出错: {e}")
        
        # 定期更新阈值，即使光照度没有显著变化
        if current_time - self.last_threshold_update_time >= self.threshold_update_interval:
            self.last_threshold_update_time = current_time
            
            try:
                # 读取当前光照度
                lux = self.opt3001.read_lux()
                smoothed = self.smooth_lux(lux)
                
                # 更新平滑值
                self.saved_smoothed_lux = smoothed
                
                logging.info(f"定期更新阈值，当前光照度: {smoothed:.1f} lux")
                
                # 重新配置阈值
                self.configure_thresholds(smoothed)
                
                # 清除可能的锁存中断并重新配置
                self.opt3001.read_register(OPT3001_I2C.REG_RESULT)
                self.opt3001.configure_interrupt()
                
            except Exception as e:
                logging.error(f"更新阈值时出错: {e}")

def find_backlight(self):
    """查找背光设备 - 只绑定DSI屏幕"""
    found = False
    
    for device in self.backlight_path.iterdir():
        if device.is_dir():
            # 只使用包含'dsi'的设备，跳过fb_st7789v
            if 'dsi' in device.name.lower():
                self.backlight_device = device
                logging.info(f"找到DSI背光设备: {device}")
                found = True
                break  # 找到DSI设备就停止
    
    if not found:
        # 如果没找到DSI设备，列出所有可用设备供调试
        logging.error("未找到DSI背光设备")
        logging.info("可用的背光设备:")
        for device in self.backlight_path.iterdir():
            if device.is_dir():
                logging.info(f"  - {device.name}")
    
    return found

def run(self):
    """主循环 - 改进版"""
    # ... 原有初始化代码 ...
    
    # 记录初始时间
    self.last_check_time = time.time()
    self.last_threshold_update_time = time.time()
    self.saved_smoothed_lux = initial_lux
    
    # 主线程循环
    try:
        while self.running:
            time.sleep(0.5)  # 短暂睡眠
            
            # 定期检查（包含阈值更新）
            self.periodic_check()
            
            # 状态监控
            if self.interrupt_count > 0 and self.interrupt_count % 10 == 0:
                logging.debug(f"已处理 {self.interrupt_count} 次中断")
                
    except KeyboardInterrupt:
        logging.info("收到退出信号")
        self.running = False
    
    # ... 清理代码 ...

if __name__ == "__main__":
    import argparse
    
    # 解析命令行参数
    parser = argparse.ArgumentParser(description='OPT3001 中断驱动自动亮度控制')
    parser.add_argument('-q', '--quiet', action='store_true', help='安静模式，只显示错误')
    parser.add_argument('-v', '--verbose', action='store_true', help='详细模式，显示调试信息')
    args = parser.parse_args()
    
    # 根据参数设置日志级别
    if args.quiet:
        log_level = logging.ERROR
    elif args.verbose:
        log_level = logging.DEBUG
    else:
        log_level = logging.WARNING
    
    # 配置日志
    logging.basicConfig(
        level=log_level,
        format='%(asctime)s - %(levelname)s - %(message)s'
    )
    
    # 运行控制器
    controller = InterruptBrightnessController()
    sys.exit(controller.run())