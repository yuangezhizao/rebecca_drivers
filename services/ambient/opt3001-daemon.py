#!/usr/bin/env python3

import smbus2
import time
import logging
import sys
import threading
from pathlib import Path
from collections import deque
import math

class OPT3001_I2C:
    """直接通过I2C访问OPT3001"""
    
    # OPT3001寄存器
    REG_RESULT = 0x00
    REG_CONFIG = 0x01
    REG_LOW_LIMIT = 0x02
    REG_HIGH_LIMIT = 0x03
    REG_MANUFACTURER_ID = 0x7E
    REG_DEVICE_ID = 0x7F
    
    # 配置位
    CONFIG_RN_MASK = 0xF000
    CONFIG_CT = 0x0800
    CONFIG_M_MASK = 0x0600
    CONFIG_OVF = 0x0100
    CONFIG_CRF = 0x0080
    CONFIG_FH = 0x0040
    CONFIG_FL = 0x0020
    CONFIG_L = 0x0010
    CONFIG_POL = 0x0008
    CONFIG_ME = 0x0004
    CONFIG_FC_MASK = 0x0003
    
    def __init__(self, bus_number=1, address=0x44):
        self.bus = smbus2.SMBus(bus_number)
        self.address = address
        self.configure()
    
    def read_register(self, register):
        """读取16位寄存器"""
        data = self.bus.read_i2c_block_data(self.address, register, 2)
        return (data[0] << 8) | data[1]
    
    def write_register(self, register, value):
        """写入16位寄存器"""
        data = [(value >> 8) & 0xFF, value & 0xFF]
        self.bus.write_i2c_block_data(self.address, register, data)
    
    def configure(self):
        """配置OPT3001为连续测量模式"""
        # 自动满量程，连续转换模式
        config = 0xC610  # 自动范围，连续模式，800ms转换时间
        self.write_register(self.REG_CONFIG, config)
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

class SmoothBrightnessController:
    def __init__(self):
        self.opt3001 = OPT3001_I2C()
        self.backlight_path = Path("/sys/class/backlight/")
        self.backlight_device = None
        
        # 亮度映射参数
        self.min_lux = 10
        self.max_lux = 10000
        self.min_brightness = 10
        self.max_brightness = 100
        
        # 超平滑过渡参数
        self.current_brightness = 50.0  # 当前实际亮度
        self.display_brightness = 50.0  # 显示亮度（用于更细腻的控制）
        self.target_brightness = 50.0   # 目标亮度
        
        # 使用三次贝塞尔曲线进行过渡
        self.transition_time = 2.0      # 总过渡时间（秒）
        self.transition_fps = 60        # 过渡帧率
        self.transition_delay = 1.0 / self.transition_fps
        self.transition_start_time = None
        self.transition_start_brightness = None
        
        # 光照度平滑处理
        self.lux_history = deque(maxlen=20)  # 更多历史数据
        self.lux_smooth_factor = 0.8     # 指数移动平均系数
        self.smoothed_lux = None
        
        # 死区设置（避免微小变化）
        self.brightness_deadzone = 0.5   # 亮度死区0.5%
        self.lux_deadzone = 0.1         # 光照度死区10%
        
        # 线程控制
        self.running = True
        self.brightness_lock = threading.Lock()
        self.transition_thread = None
        
        # 亮度缓存（避免重复写入）
        self.last_written_brightness = None
        
    def find_backlight(self):
        """查找背光设备"""
        for device in self.backlight_path.iterdir():
            if device.is_dir():
                self.backlight_device = device
                logging.info(f"找到背光设备: {device}")
                # 读取当前亮度
                try:
                    current = self.get_current_brightness_percent()
                    self.current_brightness = float(current)
                    self.display_brightness = float(current)
                    self.target_brightness = float(current)
                    logging.info(f"当前屏幕亮度: {current:.1f}%")
                except:
                    pass
                return True
        return False
    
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
            
            # 只在值真正改变时才写入（避免频繁写入）
            if brightness_value != self.last_written_brightness:
                brightness_file = self.backlight_device / "brightness"
                with open(brightness_file, 'w') as f:
                    f.write(str(brightness_value))
                self.last_written_brightness = brightness_value
            
            return True
        except Exception as e:
            logging.error(f"设置亮度失败: {e}")
            return False
    
    def cubic_bezier(self, t, p0, p1, p2, p3):
        """三次贝塞尔曲线插值"""
        u = 1 - t
        return u*u*u*p0 + 3*u*u*t*p1 + 3*u*t*t*p2 + t*t*t*p3
    
    def ease_in_out_cubic(self, t):
        """缓入缓出三次函数"""
        if t < 0.5:
            return 4 * t * t * t
        else:
            p = 2 * t - 2
            return 1 + p * p * p / 2
    
    def smooth_transition_worker(self):
        """超平滑过渡线程"""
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
                    eased_progress = self.ease_in_out_cubic(progress)
                    
                    # 计算当前亮度
                    self.current_brightness = self.transition_start_brightness + \
                        (self.target_brightness - self.transition_start_brightness) * eased_progress
                    
                    # 使用更高精度的显示亮度
                    self.display_brightness = self.current_brightness
                    
                    # 设置亮度
                    self.set_brightness_immediate(self.display_brightness)
                    
                    # 检查是否完成过渡
                    if progress >= 1.0:
                        self.current_brightness = self.target_brightness
                        self.display_brightness = self.target_brightness
                        self.transition_start_time = None
                        self.transition_start_brightness = None
                        logging.debug(f"过渡完成: {self.current_brightness:.2f}%")
            
            time.sleep(self.transition_delay)
    
    def calculate_brightness(self, lux):
        """根据光照度计算屏幕亮度 - 使用更平滑的曲线"""
        if lux <= self.min_lux:
            return float(self.min_brightness)
        elif lux >= self.max_lux:
            return float(self.max_brightness)
        else:
            # 使用更平滑的对数曲线
            log_lux = math.log10(lux)
            log_min = math.log10(self.min_lux)
            log_max = math.log10(self.max_lux)
            
            # 归一化到0-1
            normalized = (log_lux - log_min) / (log_max - log_min)
            
            # 使用平滑的S曲线
            # 调整参数使曲线更平缓
            curved = 1 / (1 + math.exp(-6 * (normalized - 0.5)))
            
            brightness = self.min_brightness + (self.max_brightness - self.min_brightness) * curved
            
            return float(brightness)
    
    def smooth_lux(self, new_lux):
        """对光照度进行平滑处理"""
        if self.smoothed_lux is None:
            self.smoothed_lux = new_lux
        else:
            # 指数移动平均
            self.smoothed_lux = self.lux_smooth_factor * self.smoothed_lux + \
                               (1 - self.lux_smooth_factor) * new_lux
        return self.smoothed_lux
    
    def should_update_brightness(self, new_lux):
        """判断是否需要更新亮度"""
        if self.smoothed_lux is None:
            return True
        
        # 计算变化百分比
        if self.smoothed_lux > 0:
            change_percent = abs(new_lux - self.smoothed_lux) / self.smoothed_lux
            return change_percent > self.lux_deadzone
        
        return True
    
    def run(self):
        """主循环"""
        if not self.find_backlight():
            logging.error("未找到背光设备")
            return 1
        
        # 启动平滑过渡线程
        self.transition_thread = threading.Thread(target=self.smooth_transition_worker)
        self.transition_thread.daemon = True
        self.transition_thread.start()
        
        logging.info("OPT3001 超平滑亮度控制服务已启动")
        
        while self.running:
            try:
                # 读取光照度
                lux = self.opt3001.read_lux()
                
                # 平滑处理
                smoothed = self.smooth_lux(lux)
                
                # 判断是否需要调整
                if self.should_update_brightness(lux):
                    new_target = self.calculate_brightness(smoothed)
                    
                    # 更新目标亮度（带死区）
                    with self.brightness_lock:
                        if abs(new_target - self.target_brightness) > self.brightness_deadzone:
                            self.target_brightness = new_target
                            # 重置过渡
                            self.transition_start_time = None
                            logging.info(f"光照度: {smoothed:.1f} lux (原始: {lux:.1f}), 目标亮度: {new_target:.1f}%")
                
                time.sleep(0.2)  # 采样频率
                
            except KeyboardInterrupt:
                logging.info("收到退出信号")
                self.running = False
                break
            except Exception as e:
                logging.error(f"错误: {e}")
                time.sleep(5)
        
        # 等待过渡线程结束
        if self.transition_thread:
            self.transition_thread.join(timeout=2)
        
        return 0

if __name__ == "__main__":
    import argparse
    
    # 解析命令行参数
    parser = argparse.ArgumentParser(description='OPT3001 自动亮度控制')
    parser.add_argument('-q', '--quiet', action='store_true', help='安静模式，只显示错误')
    parser.add_argument('-v', '--verbose', action='store_true', help='详细模式，显示调试信息')
    args = parser.parse_args()
    
    # 根据参数设置日志级别
    if args.quiet:
        log_level = logging.ERROR
    elif args.verbose:
        log_level = logging.DEBUG
    else:
        log_level = logging.WARNING  # 默认只显示警告和错误
    
    # 配置日志
    logging.basicConfig(
        level=log_level,
        format='%(asctime)s - %(levelname)s - %(message)s'
    )
    
    # 测试I2C设备
    try:
        opt = OPT3001_I2C()
        if not args.quiet:
            print(f"设备ID: 0x{opt.read_register(OPT3001_I2C.REG_DEVICE_ID):04X}")
            print(f"制造商ID: 0x{opt.read_register(OPT3001_I2C.REG_MANUFACTURER_ID):04X}")
            print(f"当前光照度: {opt.read_lux():.2f} lux")
            print("设备测试成功，启动亮度控制...\n")
    except Exception as e:
        print(f"无法访问OPT3001: {e}")
        sys.exit(1)
    
    # 运行控制器
    controller = SmoothBrightnessController()
    sys.exit(controller.run())