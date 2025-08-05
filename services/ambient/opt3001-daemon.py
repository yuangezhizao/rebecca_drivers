#!/usr/bin/env python3

import smbus2
import time
import logging
import sys
import threading
from pathlib import Path
from collections import deque
import math
from enum import Enum, auto

# 状态机定义
class DaemonState(Enum):
    STARTUP = auto()
    STABLE = auto()
    SHUTDOWN = auto()
    ERROR = auto()

class OPT3001_I2C:
    """直接通过I2C访问OPT3001"""
    
    # OPT3001寄存器
    REG_RESULT = 0x00
    REG_CONFIG = 0x01
    REG_MANUFACTURER_ID = 0x7E
    REG_DEVICE_ID = 0x7F
    
    # 配置值
    CONFIG_CONT_MODE = 0xC610     # 连续模式 (100ms), 无中断
    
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
        """配置为连续测量模式"""
        self.write_register(self.REG_CONFIG, self.CONFIG_CONT_MODE)
        time.sleep(0.1) # 等待配置生效
    
    def read_lux(self):
        """读取光照度值"""
        raw = self.read_register(self.REG_RESULT)
        exponent = (raw & 0xF000) >> 12
        mantissa = raw & 0x0FFF
        lux = 0.01 * (2 ** exponent) * mantissa
        return lux

class PollingBrightnessController:
    def __init__(self):
        self.opt3001 = OPT3001_I2C()
        self.backlight_path = Path("/sys/class/backlight/")
        self.backlight_device = None
        
        self.current_state = DaemonState.STARTUP
        
        # 轮询间隔
        self.polling_interval = 0.1 # 100ms
        
        # 亮度映射参数
        self.min_lux = 10
        self.max_lux = 10000
        self.min_brightness = 10
        self.max_brightness = 100
        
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

    def find_backlight(self):
        """查找背光设备 - 只绑定DSI屏幕"""
        for device in self.backlight_path.iterdir():
            if device.is_dir() and 'dsi' in device.name.lower():
                self.backlight_device = device
                logging.info(f"找到DSI背光设备: {device}")
                return True
        logging.error("未找到DSI背光设备")
        return False
    
    def get_max_brightness(self):
        """获取最大亮度值"""
        try:
            with open(self.backlight_device / "max_brightness", 'r') as f:
                return int(f.read().strip())
        except Exception as e:
            logging.error(f"获取最大亮度失败: {e}")
            return 255
    
    def set_brightness_immediate(self, brightness_percent):
        """立即设置屏幕亮度（百分比）"""
        try:
            max_brightness = self.get_max_brightness()
            brightness_value = int(round(max_brightness * brightness_percent / 100.0))
            brightness_value = max(0, min(brightness_value, max_brightness))
            
            if brightness_value != self.last_written_brightness:
                with open(self.backlight_device / "brightness", 'w') as f:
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
                if abs(self.target_brightness - self.current_brightness) > self.brightness_deadzone:
                    if self.transition_start_time is None:
                        self.transition_start_time = time.time()
                        self.transition_start_brightness = self.current_brightness
                        logging.debug(f"开始过渡: {self.current_brightness:.2f}% -> {self.target_brightness:.2f}%")
                
                if self.transition_start_time is not None:
                    elapsed = time.time() - self.transition_start_time
                    progress = min(elapsed / self.transition_time, 1.0)
                    eased_progress = self.ease_in_out_sine(progress)
                    
                    self.current_brightness = self.transition_start_brightness + \
                        (self.target_brightness - self.transition_start_brightness) * eased_progress
                    
                    self.set_brightness_immediate(self.current_brightness)
                    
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
        if lux >= self.max_lux:
            return float(self.max_brightness)
        
        log_lux = math.log10(lux)
        log_min = math.log10(self.min_lux)
        log_max = math.log10(self.max_lux)
        
        normalized = (log_lux - log_min) / (log_max - log_min)
        return float(self.min_brightness + (self.max_brightness - self.min_brightness) * normalized)
    
    def smooth_lux(self, new_lux):
        """对光照度进行平滑处理"""
        self.lux_history.append(new_lux)
        self.smoothed_lux = sum(self.lux_history) / len(self.lux_history)
        return self.smoothed_lux

    def poll_sensor(self):
        """轮询传感器并处理数据"""
        try:
            lux = self.opt3001.read_lux()
            smoothed_lux = self.smooth_lux(lux)
            new_target = self.calculate_brightness(smoothed_lux)

            with self.brightness_lock:
                if abs(new_target - self.target_brightness) > self.brightness_deadzone:
                    self.target_brightness = new_target
                    self.transition_start_time = None # 重置过渡
                    logging.info(f"[轮询] 光照: {lux:.1f} (平滑: {smoothed_lux:.1f}) -> 新目标亮度: {new_target:.1f}%")

        except Exception as e:
            logging.error(f"轮询传感器时出错: {e}")

    def run(self):
        """主循环 - 基于状态机和轮询"""
        self.transition_thread = threading.Thread(target=self.smooth_transition_worker)
        self.transition_thread.daemon = True
        self.transition_thread.start()

        try:
            while self.running:
                if self.current_state == DaemonState.STARTUP:
                    logging.info("状态: STARTUP")
                    if not self.find_backlight():
                        self.current_state = DaemonState.ERROR
                        continue
                    
                    try:
                        device_id = self.opt3001.read_register(OPT3001_I2C.REG_DEVICE_ID)
                        logging.info(f"OPT3001设备ID: 0x{device_id:04X}")
                        
                        self.opt3001.configure_continuous()
                        time.sleep(0.2) # 等待第一次转换
                        
                        initial_lux = self.opt3001.read_lux()
                        self.smoothed_lux = initial_lux
                        logging.info(f"初始光照度: {initial_lux:.1f} lux")
                        
                        initial_brightness = self.calculate_brightness(initial_lux)
                        logging.info(f"设置初始亮度: {initial_brightness:.1f}%")
                        
                        self.current_brightness = initial_brightness
                        self.target_brightness = initial_brightness
                        self.set_brightness_immediate(initial_brightness)
                        
                        logging.info("OPT3001 轮询驱动亮度控制服务已启动")
                        self.current_state = DaemonState.STABLE
                        
                    except Exception as e:
                        logging.error(f"初始化OPT3001失败: {e}")
                        self.current_state = DaemonState.ERROR

                elif self.current_state == DaemonState.STABLE:
                    self.poll_sensor()
                    time.sleep(self.polling_interval)

                elif self.current_state == DaemonState.ERROR:
                    logging.error("状态: ERROR. 服务将退出。")
                    self.running = False

                elif self.current_state == DaemonState.SHUTDOWN:
                    logging.info("状态: SHUTDOWN")
                    self.running = False

        except KeyboardInterrupt:
            logging.info("收到退出信号")
            self.current_state = DaemonState.SHUTDOWN
        
        # 清理
        self.running = False
        if self.transition_thread:
            self.transition_thread.join(timeout=2)
        
        return 1 if self.current_state == DaemonState.ERROR else 0

if __name__ == "__main__":
    import argparse
    
    parser = argparse.ArgumentParser(description='OPT3001 轮询驱动自动亮度控制')
    parser.add_argument('-q', '--quiet', action='store_true', help='安静模式，只显示错误')
    parser.add_argument('-v', '--verbose', action='store_true', help='详细模式，显示调试信息')
    args = parser.parse_args()
    
    log_level = logging.ERROR if args.quiet else (logging.DEBUG if args.verbose else logging.INFO)
    
    logging.basicConfig(level=log_level, format='%(asctime)s - %(levelname)s - %(message)s')
    
    controller = PollingBrightnessController()
    sys.exit(controller.run())