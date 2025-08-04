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
#define TRANSITION_TIME    1.5 
#define TRANSITION_FPS     120 
#define BRIGHTNESS_DEADZONE 1.0
#define THRESHOLD_FACTOR   0.3      // 阈值设置因子（30%变化触发）

// 全局变量
static volatile int running = 1;
static int i2c_fd = -1;
static int gpio_fd = -1;
static int gpio_chip_fd = -1;
static char *backlight_path = NULL;
static int max_brightness = 255;
static pthread_mutex_t brightness_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t brightness_cond = PTHREAD_COND_INITIALIZER;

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
double smooth_lux_advanced(double new_lux);
void *transition_thread(void *arg);

// 信号处理
void signal_handler(int sig) {
    syslog(LOG_INFO, "收到退出信号 %d", sig);
    running = 0;
    // 唤醒可能正在等待的线程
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
    // 使用更小的阈值因子，提高灵敏度
    double factor = THRESHOLD_FACTOR;
    
    // 在暗环境下使用更小的阈值
    if (current_lux < 50) {
        factor = 0.2;  // 20%变化就触发
    }
    
    double low_threshold = current_lux * (1 - factor);
    double high_threshold = current_lux * (1 + factor);
    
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

// 初始化GPIO（使用事件接口）- 优化版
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
    req.eventflags = GPIOEVENT_REQUEST_BOTH_EDGES;  // 改为双边沿触发，提高响应
    strcpy(req.consumer_label, "opt3001-daemon");
    
    if (ioctl(gpio_chip_fd, GPIO_GET_LINEEVENT_IOCTL, &req) < 0) {
        syslog(LOG_ERR, "无法设置GPIO事件: %s", strerror(errno));
        close(gpio_chip_fd);
        return -1;
    }
    
    gpio_fd = req.fd;
    close(gpio_chip_fd);
    
    syslog(LOG_INFO, "GPIO%d事件监听初始化完成", INT_PIN);
    return 0;
}

// 等待GPIO中断 - 优化版
int wait_for_interrupt(int timeout_ms) {
    struct pollfd pfd;
    struct gpioevent_data event;
    
    pfd.fd = gpio_fd;
    pfd.events = POLLIN | POLLPRI;  // 添加POLLPRI提高优先级
    pfd.revents = 0;
    
    int ret = poll(&pfd, 1, timeout_ms);
    
    if (ret > 0) {
        // 读取所有待处理的事件
        while (read(gpio_fd, &event, sizeof(event)) == sizeof(event)) {
            // 只处理下降沿
            if (event.id == GPIOEVENT_EVENT_FALLING_EDGE) {
                return 1;
            }
        }
    }
    
    return 0;
}

// 处理中断（优化版）
void handle_interrupt(void) {
    double current_time = get_time_ms();
    
    // 防抖：减少到50ms
    if (current_time - state.last_interrupt_time < 50) {  
        return;
    }
    
    state.last_interrupt_time = current_time;
    state.interrupt_count++;
    
    // 读取当前状态
    uint16_t config = i2c_read_word(i2c_fd, OPT3001_REG_CONFIG);
    double lux = read_lux();
    
    syslog(LOG_DEBUG, "中断 #%d: 光照度=%.1f lux, 配置=0x%04X", 
           state.interrupt_count, lux, config);
    
    // 检查中断类型
    if (config & 0x0020) {  // FL: 低限标志
        syslog(LOG_INFO, "光照度低于阈值: %.1f lux", lux);
    }
    if (config & 0x0040) {  // FH: 高限标志
        syslog(LOG_INFO, "光照度高于阈值: %.1f lux", lux);
    }
    
    // 更新平滑值
    double smoothed = smooth_lux_advanced(lux);
    
    // 计算新的目标亮度
    double new_target = calculate_brightness(smoothed);
    
    pthread_mutex_lock(&brightness_lock);
    if (fabs(new_target - state.target_brightness) > BRIGHTNESS_DEADZONE) {
        state.target_brightness = new_target;
        state.transitioning = 0;  // 重新开始过渡
        syslog(LOG_INFO, "光照度: %.1f lux (平滑: %.1f), 目标亮度: %.1f%%", 
               lux, smoothed, new_target);
        
        // 唤醒过渡线程
        pthread_cond_signal(&brightness_cond);
    }
    pthread_mutex_unlock(&brightness_lock);
    
    // 基于新的光照度重新配置阈值
    configure_thresholds(smoothed);
    
    // 清除中断标志（通过读取结果寄存器）
    i2c_read_word(i2c_fd, OPT3001_REG_RESULT);
}

// 初始化OPT3001（中断模式）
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
    
    // 先配置为连续模式读取初始值
    i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_CONT_MODE);
    usleep(200000);  // 等待一次转换
    
    // 读取初始光照度
    double initial_lux = read_lux();
    state.smoothed_lux = initial_lux;
    syslog(LOG_INFO, "初始光照度: %.1f lux", initial_lux);
    
    // 设置初始阈值
    configure_thresholds(initial_lux);
    
    // 配置为中断模式
    i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_INT_MODE);
    
    // 读取设备ID验证
    uint16_t device_id = i2c_read_word(i2c_fd, OPT3001_REG_DEVICE_ID);
    syslog(LOG_INFO, "OPT3001设备ID: 0x%04X", device_id);
    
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
    char path[512];  // 增大缓冲区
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
                
                // 读取当前亮度
                double current = get_current_brightness();
                state.current_brightness = current;
                state.target_brightness = current;
                
                syslog(LOG_INFO, "找到DSI背光设备: %s, 最大亮度: %d, 当前亮度: %.1f%%", 
                       backlight_path, max_brightness, current);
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
    
    // 避免重复写入相同值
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

// 更平滑的缓动函数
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
        // 使用更平缓的对数曲线
        double log_lux = log10(lux);
        double log_min = log10(MIN_LUX);
        double log_max = log10(MAX_LUX);
        
        // 归一化到0-1
        double normalized = (log_lux - log_min) / (log_max - log_min);
        
        // 使用更平缓的S曲线
        double curved = 1.0 / (1.0 + exp(-5.0 * (normalized - 0.5)));
        
        return MIN_BRIGHTNESS + (MAX_BRIGHTNESS - MIN_BRIGHTNESS) * curved;
    }
}

// 改进的光照度平滑 - 减少历史数据权重，提高响应速度
double smooth_lux_advanced(double new_lux) {
    // 添加到历史记录
    state.last_lux_values[state.lux_index] = new_lux;
    state.lux_index = (state.lux_index + 1) % 10;
    if (state.lux_count < 10) state.lux_count++;
    
    // 只使用最近的3个值，提高响应速度
    int samples_to_use = state.lux_count < 3 ? state.lux_count : 3;
    double weighted_sum = 0;
    double weight_total = 0;
    
    for (int i = 0; i < samples_to_use; i++) {
        int idx = (state.lux_index - 1 - i + 10) % 10;
        double weight = exp(-i * 0.5);  // 更陡的衰减，让新值权重更高
        weighted_sum += state.last_lux_values[idx] * weight;
        weight_total += weight;
    }
    
    return weighted_sum / weight_total;
}

// 更快速的缓动函数 - 使用二次函数代替正弦
double ease_in_out_quad(double t) {
    if (t < 0.5) {
        return 2 * t * t;
    } else {
        return -1 + (4 - 2 * t) * t;
    }
}

// 过渡线程 - 优化版
void *transition_thread(void *arg) {
    struct timespec req = {0, 1000000000 / TRANSITION_FPS}; // 纳秒
    
    while (running) {
        pthread_mutex_lock(&brightness_lock);
        
        // 等待亮度变化信号
        while (running && fabs(state.target_brightness - state.current_brightness) <= BRIGHTNESS_DEADZONE) {
            pthread_cond_wait(&brightness_cond, &brightness_lock);
        }
        
        if (!running) {
            pthread_mutex_unlock(&brightness_lock);
            break;
        }
        
        // 开始新的过渡
        if (!state.transitioning) {
            state.transitioning = 1;
            state.transition_start_time = get_time_ms();
            state.transition_start_brightness = state.current_brightness;
            syslog(LOG_DEBUG, "开始平滑过渡: %.2f%% -> %.2f%%", 
                   state.current_brightness, state.target_brightness);
        }
        
        pthread_mutex_unlock(&brightness_lock);
        
        // 执行过渡动画
        while (state.transitioning && running) {
            pthread_mutex_lock(&brightness_lock);
            
            double elapsed_ms = get_time_ms() - state.transition_start_time;
            double progress = fmin(elapsed_ms / (TRANSITION_TIME * 1000.0), 1.0);
            
            // 使用更快的缓动函数
            double eased_progress = ease_in_out_quad(progress);
            
            // 计算当前亮度
            double new_brightness = state.transition_start_brightness + 
                (state.target_brightness - state.transition_start_brightness) * eased_progress;
            
            // 降低更新阈值到0.2%，使过渡更平滑
            if (fabs(new_brightness - state.current_brightness) > 0.2) {
                state.current_brightness = new_brightness;
                set_brightness(state.current_brightness);
            }
            
            // 检查是否完成过渡
            if (progress >= 1.0) {
                state.current_brightness = state.target_brightness;
                state.transitioning = 0;
                set_brightness(state.current_brightness);  // 确保设置到最终值
                syslog(LOG_DEBUG, "过渡完成: %.2f%%", state.current_brightness);
            }
            
            pthread_mutex_unlock(&brightness_lock);
            
            if (state.transitioning) {
                nanosleep(&req, NULL);  // 过渡期间的帧率控制
            }
        }
    }
    
    return NULL;
}

// 主循环（优化版）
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
    
    // 初始化设备
    if (init_gpio() < 0) {
        syslog(LOG_ERR, "初始化GPIO失败");
        return 1;
    }
    
    if (init_opt3001() < 0) {
        syslog(LOG_ERR, "初始化OPT3001失败");
        close(gpio_fd);
        return 1;
    }
    
    if (find_backlight() < 0) {
        syslog(LOG_ERR, "查找背光设备失败");
        close(i2c_fd);
        close(gpio_fd);
        return 1;
    }
    
    // 创建过渡线程
    pthread_t tid;
    if (pthread_create(&tid, NULL, transition_thread, NULL) != 0) {
        syslog(LOG_ERR, "创建过渡线程失败");
        close(i2c_fd);
        close(gpio_fd);
        return 1;
    }
    
    syslog(LOG_INFO, "OPT3001亮度控制服务已启动（中断模式）");
    
    // 主循环：等待中断
    while (running) {
        // 等待GPIO中断，超时10秒用于定期检查
        if (wait_for_interrupt(10000)) {
            handle_interrupt();
        } else {
            // 超时检查，可以用于健康监控
            syslog(LOG_DEBUG, "主循环心跳");
        }
    }
    
    // 清理
    pthread_cond_broadcast(&brightness_cond);  // 确保线程能退出
    pthread_join(tid, NULL);
    pthread_cond_destroy(&brightness_cond);
    pthread_mutex_destroy(&brightness_lock);
    close(i2c_fd);
    close(gpio_fd);
    free(backlight_path);
    closelog();
    
    return 0;
}