#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h> 
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <pthread.h>
#include <time.h>
#include <syslog.h>
#include <linux/i2c-dev.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <sys/time.h>
#include <poll.h>
#include <linux/gpio.h>

// GPIO配置
#define GPIO_CHIP "/dev/gpiochip0"
#define INT_PIN 26  // OPT3001的中断引脚

// OPT3001寄存器定义
#define OPT3001_REG_RESULT          0x00
#define OPT3001_REG_CONFIG          0x01
#define OPT3001_REG_LOW_LIMIT       0x02
#define OPT3001_REG_HIGH_LIMIT      0x03
#define OPT3001_REG_MANUFACTURER_ID 0x7E
#define OPT3001_REG_DEVICE_ID       0x7F

// 配置值
#define OPT3001_CONFIG_INT_MODE     0xCE10  // 连续模式，中断使能，锁存
#define OPT3001_CONFIG_CONT_MODE    0xC610  // 连续模式，无中断

#define DEFAULT_I2C_BUS     1
#define DEFAULT_I2C_ADDR    0x44
#define MIN_LUX            10.0
#define MAX_LUX            10000.0
#define MIN_BRIGHTNESS     10.0
#define MAX_BRIGHTNESS     100.0
#define TRANSITION_TIME    2.0   
#define TRANSITION_FPS     60    
#define BRIGHTNESS_DEADZONE 0.5  
#define THRESHOLD_FACTOR   0.3      // 阈值设置因子（30%变化触发）
#define CHECK_INTERVAL     5000     // 5秒检查一次
#define THRESHOLD_UPDATE_INTERVAL 5000  // 5秒更新一次阈值

// 全局变量
static volatile int running = 1;
static int i2c_fd = -1;
static int gpio_fd = -1;
static int gpio_chip_fd = -1;
static char *backlight_path = NULL;
static int max_brightness = 255;
static pthread_mutex_t brightness_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t brightness_cond = PTHREAD_COND_INITIALIZER;
static double last_check_time = 0;  
static double last_threshold_update_time = 0;
static double saved_smoothed_lux = -1.0;

// 获取高精度时间（毫秒）
double get_time_ms(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec * 1000.0 + tv.tv_usec / 1000.0;
}

// 亮度控制结构
typedef struct {
    double current_brightness;
    double target_brightness;
    double transition_start_brightness;
    double smoothed_lux;
    double transition_start_time;
    int last_written_brightness;
    int transitioning;
    double last_lux_values[10];
    int lux_index;
    int lux_count;
    double last_interrupt_time;
    int interrupt_count;
} brightness_state_t;

static brightness_state_t state = {
    .current_brightness = 50.0,
    .target_brightness = 50.0,
    .transition_start_brightness = 50.0,
    .smoothed_lux = -1.0,
    .transition_start_time = 0,
    .last_written_brightness = -1,
    .transitioning = 0,
    .lux_index = 0,
    .lux_count = 0,
    .last_interrupt_time = 0,
    .interrupt_count = 0
};

// 函数声明
void signal_handler(int sig);
int i2c_write_word(int fd, uint8_t reg, uint16_t value);
uint16_t i2c_read_word(int fd, uint8_t reg);
uint16_t calculate_threshold_register(double lux_value);
void configure_thresholds(double current_lux);
int init_gpio(void);
int wait_for_interrupt(int timeout_ms);
void handle_interrupt(void);
int init_opt3001(void);
double read_lux(void);
double get_current_brightness(void);
int find_backlight(void);
int set_brightness(double brightness_percent);
double ease_in_out_sine(double t);
double calculate_brightness(double lux);
double smooth_lux(double new_lux);
void *transition_thread(void *arg);
void periodic_check(void);

// 信号处理
void signal_handler(int sig) {
    syslog(LOG_INFO, "收到退出信号 %d", sig);
    running = 0;
    pthread_cond_broadcast(&brightness_cond);
}

// I2C读写函数
int i2c_write_word(int fd, uint8_t reg, uint16_t value) {
    uint8_t buf[3];
    buf[0] = reg;
    buf[1] = (value >> 8) & 0xFF;
    buf[2] = value & 0xFF;
    
    if (write(fd, buf, 3) != 3) {
        syslog(LOG_ERR, "I2C写入失败: %s", strerror(errno));
        return -1;
    }
    return 0;
}

uint16_t i2c_read_word(int fd, uint8_t reg) {
    uint8_t buf[2];
    
    if (write(fd, &reg, 1) != 1) {
        syslog(LOG_ERR, "I2C写入寄存器地址失败: %s", strerror(errno));
        return 0;
    }
    
    if (read(fd, buf, 2) != 2) {
        syslog(LOG_ERR, "I2C读取失败: %s", strerror(errno));
        return 0;
    }
    
    return (buf[0] << 8) | buf[1];
}

// 计算阈值寄存器值
uint16_t calculate_threshold_register(double lux_value) {
    int exp = 0;
    while (lux_value > 0.01 * pow(2, exp) * 0xFFF && exp < 15) {
        exp++;
    }
    
    int mantissa = (int)(lux_value / (0.01 * pow(2, exp)));
    mantissa = mantissa > 0xFFF ? 0xFFF : mantissa;
    
    return (exp << 12) | mantissa;
}

// 配置中断阈值
void configure_thresholds(double current_lux) {
    double factor;
    
    // 根据光照度范围动态调整因子
    if (current_lux < 20) {
        factor = 0.6;  // 极暗环境，更大的触发范围
    } else if (current_lux < 50) {
        factor = 0.5;  // 暗环境
    } else if (current_lux < 200) {
        factor = 0.4;  // 较暗环境
    } else if (current_lux < 1000) {
        factor = 0.3;  // 正常环境
    } else {
        factor = 0.25; // 明亮环境，更精细的控制
    }
    
    double low_threshold = current_lux * (1 - factor);
    double high_threshold = current_lux * (1 + factor);
    
    // 确保最小阈值范围，防止在极暗环境下阈值设置错误
    if (current_lux < 20) {
        low_threshold = fmax(0.01, current_lux * 0.4);
        high_threshold = fmax(current_lux * 3, 50.0);
    } else if (current_lux < 100) {
        double min_range = 50.0;
        if (high_threshold - low_threshold < min_range) {
            high_threshold = current_lux + min_range / 2;
            low_threshold = fmax(0.01, current_lux - min_range / 2);
        }
    }
    
    // 最终验证：确保高阈值大于低阈值
    if (high_threshold <= low_threshold) {
        high_threshold = low_threshold + 10.0;
    }
    
    // 限制范围
    low_threshold = fmax(0.01, low_threshold);
    high_threshold = fmin(83865.0, high_threshold);
    
    uint16_t low_value = calculate_threshold_register(low_threshold);
    uint16_t high_value = calculate_threshold_register(high_threshold);
    
    i2c_write_word(i2c_fd, OPT3001_REG_LOW_LIMIT, low_value);
    i2c_write_word(i2c_fd, OPT3001_REG_HIGH_LIMIT, high_value);
    
    syslog(LOG_INFO, "设置中断阈值: %.1f - %.1f lux (当前: %.1f lux, 因子: %.1f%%)", 
           low_threshold, high_threshold, current_lux, factor * 100);
}

// 初始化GPIO - 使用下降沿触发
int init_gpio(void) {
    struct gpioevent_request req;
    
    gpio_chip_fd = open(GPIO_CHIP, O_RDWR);
    if (gpio_chip_fd < 0) {
        syslog(LOG_ERR, "无法打开GPIO芯片: %s", strerror(errno));
        return -1;
    }
    
    memset(&req, 0, sizeof(req));
    req.lineoffset = INT_PIN;
    req.handleflags = GPIOHANDLE_REQUEST_INPUT | GPIOHANDLE_REQUEST_BIAS_PULL_UP;
    req.eventflags = GPIOEVENT_REQUEST_FALLING_EDGE;  // 只检测下降沿
    strcpy(req.consumer_label, "opt3001-daemon");
    
    if (ioctl(gpio_chip_fd, GPIO_GET_LINEEVENT_IOCTL, &req) < 0) {
        syslog(LOG_ERR, "无法设置GPIO事件: %s", strerror(errno));
        close(gpio_chip_fd);
        return -1;
    }
    
    gpio_fd = req.fd;
    close(gpio_chip_fd);
    
    syslog(LOG_INFO, "GPIO%d中断配置完成", INT_PIN);
    return 0;
}

// 等待GPIO中断
int wait_for_interrupt(int timeout_ms) {
    struct pollfd pfd;
    struct gpioevent_data event;
    
    pfd.fd = gpio_fd;
    pfd.events = POLLIN;
    pfd.revents = 0;
    
    int ret = poll(&pfd, 1, timeout_ms);
    
    if (ret > 0 && (pfd.revents & POLLIN)) {
        if (read(gpio_fd, &event, sizeof(event)) == sizeof(event)) {
            return 1;
        }
    }
    
    return 0;
}

// 处理中断
void handle_interrupt(void) {
    double current_time = get_time_ms();
    
    // 防抖：50ms
    if (current_time - state.last_interrupt_time < 50) {  
        return;
    }
    
    state.last_interrupt_time = current_time;
    state.interrupt_count++;
    
    // 先读取结果寄存器清除中断
    uint16_t result = i2c_read_word(i2c_fd, OPT3001_REG_RESULT);
    
    // 读取配置寄存器
    uint16_t config = i2c_read_word(i2c_fd, OPT3001_REG_CONFIG);
    
    // 从结果寄存器获取光照度
    int exponent = (result & 0xF000) >> 12;
    int mantissa = result & 0x0FFF;
    double lux = 0.01 * pow(2, exponent) * mantissa;
    
    syslog(LOG_DEBUG, "中断 #%d: 光照度=%.1f lux, 配置=0x%04X", 
           state.interrupt_count, lux, config);
    
    // 更新平滑值
    double smoothed = smooth_lux(lux);
    saved_smoothed_lux = smoothed;
    
    // 计算新的目标亮度
    double new_target = calculate_brightness(smoothed);
    
    pthread_mutex_lock(&brightness_lock);
    if (fabs(new_target - state.target_brightness) > BRIGHTNESS_DEADZONE) {
        state.target_brightness = new_target;
        state.transitioning = 0;  // 重置过渡状态
        syslog(LOG_INFO, "光照度: %.1f lux (平滑: %.1f), 目标亮度: %.1f%%", 
               lux, smoothed, new_target);
        pthread_cond_signal(&brightness_cond);
    }
    pthread_mutex_unlock(&brightness_lock);
    
    // 基于新的光照度重新配置阈值
    configure_thresholds(smoothed);
    
    // 更新阈值更新时间
    last_threshold_update_time = current_time;
    
    // 如果有中断标志，重新配置中断模式
    if (config & 0x0060) {  // FL或FH标志
        i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_INT_MODE);
    }
}

// 初始化OPT3001
int init_opt3001(void) {
    char filename[20];
    
    snprintf(filename, 19, "/dev/i2c-%d", DEFAULT_I2C_BUS);
    i2c_fd = open(filename, O_RDWR);
    if (i2c_fd < 0) {
        syslog(LOG_ERR, "无法打开I2C设备: %s", strerror(errno));
        return -1;
    }
    
    if (ioctl(i2c_fd, I2C_SLAVE, DEFAULT_I2C_ADDR) < 0) {
        syslog(LOG_ERR, "无法设置I2C地址: %s", strerror(errno));
        close(i2c_fd);
        return -1;
    }
    
    // 读取设备ID验证
    uint16_t device_id = i2c_read_word(i2c_fd, OPT3001_REG_DEVICE_ID);
    syslog(LOG_INFO, "OPT3001设备ID: 0x%04X", device_id);
    
    // 先配置为连续模式读取初始值
    i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_CONT_MODE);
    usleep(200000);  // 等待一次转换
    
    // 读取初始光照度
    double initial_lux = read_lux();
    state.smoothed_lux = initial_lux;
    saved_smoothed_lux = initial_lux;
    syslog(LOG_INFO, "初始光照度: %.1f lux", initial_lux);
    
    // 根据初始光照度立即设置屏幕亮度
    double initial_brightness = calculate_brightness(initial_lux);
    syslog(LOG_INFO, "根据光照度设置初始亮度: %.1f%%", initial_brightness);
    
    // 直接设置亮度，不需要过渡
    state.current_brightness = initial_brightness;
    state.target_brightness = initial_brightness;
    set_brightness(initial_brightness);
    
    // 设置初始阈值
    configure_thresholds(initial_lux);
    
    // 配置为中断模式
    i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_INT_MODE);
    
    return 0;
}

// 读取光照度
double read_lux(void) {
    uint16_t raw = i2c_read_word(i2c_fd, OPT3001_REG_RESULT);
    
    int exponent = (raw & 0xF000) >> 12;
    int mantissa = raw & 0x0FFF;
    
    double lux = 0.01 * pow(2, exponent) * mantissa;
    return lux;
}

// 获取当前亮度
double get_current_brightness(void) {
    char brightness_path[512];
    snprintf(brightness_path, sizeof(brightness_path), "%s/brightness", backlight_path);
    
    FILE *fp = fopen(brightness_path, "r");
    if (fp) {
        int current;
        fscanf(fp, "%d", &current);
        fclose(fp);
        return (double)current * 100.0 / max_brightness;
    }
    return 50.0;
}

// 查找背光设备，只绑定DSI屏幕
int find_backlight(void) {
    DIR *dir;
    struct dirent *ent;
    char path[512];
    int found = 0;
    
    dir = opendir("/sys/class/backlight");
    if (dir == NULL) {
        syslog(LOG_ERR, "无法打开背光目录");
        return -1;
    }
    
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        
        // 只查找DSI设备，跳过fb_st7789v
        if (strstr(ent->d_name, "dsi") != NULL) {
            snprintf(path, sizeof(path), "/sys/class/backlight/%s", ent->d_name);
            backlight_path = strdup(path);
            
            // 读取最大亮度
            char max_path[512];
            snprintf(max_path, sizeof(max_path), "%s/max_brightness", backlight_path);
            
            FILE *fp = fopen(max_path, "r");
            if (fp) {
                fscanf(fp, "%d", &max_brightness);
                fclose(fp);
                
                syslog(LOG_INFO, "找到DSI背光设备: %s, 最大亮度: %d", 
                       backlight_path, max_brightness);
                found = 1;
                break; 
            }
        }
    }
    
    closedir(dir);
    
    if (!found) {
        syslog(LOG_ERR, "未找到DSI背光设备");
        return -1;
    }
    
    return 0;
}

// 设置屏幕亮度
int set_brightness(double brightness_percent) {
    int brightness_value = (int)round(max_brightness * brightness_percent / 100.0);
    brightness_value = brightness_value < 0 ? 0 : (brightness_value > max_brightness ? max_brightness : brightness_value);
    
    // 只在值真正改变时才写入
    if (brightness_value == state.last_written_brightness) {
        return 0;
    }
    
    char brightness_path[512];
    snprintf(brightness_path, sizeof(brightness_path), "%s/brightness", backlight_path);
    
    FILE *fp = fopen(brightness_path, "w");
    if (fp == NULL) {
        syslog(LOG_ERR, "无法设置亮度: %s", strerror(errno));
        return -1;
    }
    
    fprintf(fp, "%d", brightness_value);
    fclose(fp);
    
    state.last_written_brightness = brightness_value;
    return 0;
}

// 正弦缓动函数
double ease_in_out_sine(double t) {
    return -(cos(M_PI * t) - 1) / 2;
}

// 计算目标亮度
double calculate_brightness(double lux) {
    if (lux <= MIN_LUX) {
        return MIN_BRIGHTNESS;
    } else if (lux >= MAX_LUX) {
        return MAX_BRIGHTNESS;
    } else {
        // 对数曲线映射
        double log_lux = log10(lux);
        double log_min = log10(MIN_LUX);
        double log_max = log10(MAX_LUX);
        
        double normalized = (log_lux - log_min) / (log_max - log_min);
        double curved = 1.0 / (1.0 + exp(-6 * (normalized - 0.5)));
        
        return MIN_BRIGHTNESS + (MAX_BRIGHTNESS - MIN_BRIGHTNESS) * curved;
    }
}

// 光照度平滑
double smooth_lux(double new_lux) {
    // 添加到历史记录
    state.last_lux_values[state.lux_index] = new_lux;
    state.lux_index = (state.lux_index + 1) % 10;
    if (state.lux_count < 10) state.lux_count++;
    
    // 使用加权平均
    double weighted_sum = 0;
    double weight_total = 0;
    
    for (int i = 0; i < state.lux_count; i++) {
        int idx = (state.lux_index - 1 - i + 10) % 10;
        double weight = exp(-i * 0.3);
        weighted_sum += state.last_lux_values[idx] * weight;
        weight_total += weight;
    }
    
    state.smoothed_lux = weighted_sum / weight_total;
    return state.smoothed_lux;
}

// 过渡线程
void *transition_thread(void *arg) {
    struct timespec req = {0, 1000000000 / TRANSITION_FPS};
    
    while (running) {
        pthread_mutex_lock(&brightness_lock);
        
        // 检查是否需要开始新的过渡
        double diff = fabs(state.target_brightness - state.current_brightness);
        if (diff > BRIGHTNESS_DEADZONE) {
            if (state.transition_start_time == 0) {
                state.transition_start_time = get_time_ms();
                state.transition_start_brightness = state.current_brightness;
                syslog(LOG_DEBUG, "开始过渡: %.2f%% -> %.2f%%", 
                       state.current_brightness, state.target_brightness);
            }
            
            // 执行过渡
            double elapsed = (get_time_ms() - state.transition_start_time) / 1000.0;
            double progress = fmin(elapsed / TRANSITION_TIME, 1.0);
            
            // 使用缓动函数
            double eased_progress = ease_in_out_sine(progress);
            
            // 计算当前亮度
            state.current_brightness = state.transition_start_brightness + 
                (state.target_brightness - state.transition_start_brightness) * eased_progress;
            
            // 设置亮度
            set_brightness(state.current_brightness);
            
            // 检查是否完成过渡
            if (progress >= 1.0) {
                state.current_brightness = state.target_brightness;
                state.transition_start_time = 0;
                syslog(LOG_DEBUG, "过渡完成: %.2f%%", state.current_brightness);
            }
        } else {
            // 等待新的亮度变化
            state.transition_start_time = 0;
            pthread_cond_wait(&brightness_cond, &brightness_lock);
        }
        
        pthread_mutex_unlock(&brightness_lock);
        
        if (state.transition_start_time > 0) {
            nanosleep(&req, NULL);
        }
    }
    
    return NULL;
}

// 定期检查
void periodic_check(void) {
    double current_time = get_time_ms();
    
    // 定期检查光照度变化
    if (current_time - last_check_time >= CHECK_INTERVAL) {
        last_check_time = current_time;
        
        // 主动读取光照度
        double lux = read_lux();
        double smoothed = smooth_lux(lux);
        
        // 检查是否有显著变化
        if (saved_smoothed_lux > 0) {
            double change_ratio = fabs(smoothed - saved_smoothed_lux) / saved_smoothed_lux;
            if (change_ratio > 0.5) {  // 变化超过50%
                syslog(LOG_INFO, "定期检查发现光照度显著变化: %.1f -> %.1f lux", 
                       saved_smoothed_lux, smoothed);
                
                // 更新状态
                saved_smoothed_lux = smoothed;
                double new_target = calculate_brightness(smoothed);
                
                pthread_mutex_lock(&brightness_lock);
                if (fabs(new_target - state.target_brightness) > BRIGHTNESS_DEADZONE) {
                    state.target_brightness = new_target;
                    state.transition_start_time = 0;  // 重置过渡
                    pthread_cond_signal(&brightness_cond);
                    syslog(LOG_INFO, "更新目标亮度: %.1f%%", new_target);
                }
                pthread_mutex_unlock(&brightness_lock);
                
                // 重新配置阈值
                configure_thresholds(smoothed);
                last_threshold_update_time = current_time;
                
                // 清除可能的锁存中断
                i2c_read_word(i2c_fd, OPT3001_REG_RESULT);
                i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_INT_MODE);
            }
        } else {
            saved_smoothed_lux = smoothed;
        }
    }
    
    // 定期更新阈值
    if (current_time - last_threshold_update_time >= THRESHOLD_UPDATE_INTERVAL) {
        last_threshold_update_time = current_time;
        
        // 读取当前光照度
        double lux = read_lux();
        double smoothed = smooth_lux(lux);
        
        // 更新平滑值
        saved_smoothed_lux = smoothed;
        
        syslog(LOG_INFO, "定期更新阈值，当前光照度: %.1f lux", smoothed);
        
        // 重新配置阈值
        configure_thresholds(smoothed);
        
        // 清除可能的锁存中断并重新配置
        i2c_read_word(i2c_fd, OPT3001_REG_RESULT);
        i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_INT_MODE);
    }
}

// 主函数
int main(int argc, char *argv[]) {
    int quiet = 0;
    int verbose = 0;
    
    // 解析命令行参数
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "--quiet") == 0) {
            quiet = 1;
        } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
            verbose = 1;
        }
    }
    
    // 初始化syslog
    int log_level = quiet ? LOG_ERR : (verbose ? LOG_DEBUG : LOG_WARNING);
    setlogmask(LOG_UPTO(log_level));
    openlog("opt3001-daemon", LOG_PID | LOG_CONS, LOG_DAEMON);
    
    // 设置信号处理
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    // 1. 首先查找背光设备
    if (find_backlight() < 0) {
        syslog(LOG_ERR, "查找背光设备失败");
        return 1;
    }
    
    // 2. 初始化GPIO
    if (init_gpio() < 0) {
        syslog(LOG_ERR, "初始化GPIO失败");
        free(backlight_path);
        return 1;
    }
    
    // 3. 最后初始化OPT3001（这样就能正确设置初始亮度了）
    if (init_opt3001() < 0) {
        syslog(LOG_ERR, "初始化OPT3001失败");
        close(gpio_fd);
        free(backlight_path);
        return 1;
    }
    
    // 创建过渡线程
    pthread_t tid;
    if (pthread_create(&tid, NULL, transition_thread, NULL) != 0) {
        syslog(LOG_ERR, "创建过渡线程失败");
        close(i2c_fd);
        close(gpio_fd);
        free(backlight_path);
        return 1;
    }
    
    syslog(LOG_INFO, "OPT3001亮度控制服务已启动（中断模式）");
    syslog(LOG_INFO, "等待GPIO%d中断...", INT_PIN);
    
    // 记录初始时间
    last_check_time = get_time_ms();
    last_threshold_update_time = get_time_ms();
    
    // 主循环：等待中断
    while (running) {
        // 等待GPIO中断，超时500ms
        if (wait_for_interrupt(500)) {
            handle_interrupt();
        }
        
        // 定期检查（包含阈值更新）
        periodic_check();
        
        // 状态监控
        if (state.interrupt_count > 0 && state.interrupt_count % 10 == 0) {
            syslog(LOG_DEBUG, "已处理 %d 次中断", state.interrupt_count);
        }
    }
    
    // 清理
    pthread_cond_broadcast(&brightness_cond);
    pthread_join(tid, NULL);
    pthread_cond_destroy(&brightness_cond);
    pthread_mutex_destroy(&brightness_lock);
    close(i2c_fd);
    close(gpio_fd);
    free(backlight_path);
    closelog();
    
    return 0;
}