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

// OPT3001寄存器定义
#define OPT3001_REG_RESULT          0x00
#define OPT3001_REG_CONFIG          0x01
#define OPT3001_REG_LOW_LIMIT       0x02
#define OPT3001_REG_HIGH_LIMIT      0x03
#define OPT3001_REG_MANUFACTURER_ID 0x7E
#define OPT3001_REG_DEVICE_ID       0x7F

// 配置值
#define OPT3001_CONFIG_CONT_MODE    0xC610  // 连续模式，自动范围

// 默认参数
#define DEFAULT_I2C_BUS     1
#define DEFAULT_I2C_ADDR    0x44
#define MIN_LUX            10.0
#define MAX_LUX            10000.0
#define MIN_BRIGHTNESS     10.0
#define MAX_BRIGHTNESS     100.0
#define TRANSITION_TIME    3.0      // 增加过渡时间到3秒
#define TRANSITION_FPS     120      // 提高帧率到120fps
#define BRIGHTNESS_DEADZONE 1.0     // 增加死区到1%
#define LUX_DEADZONE       0.15     // 增加光照度死区到15%
#define LUX_SMOOTH_FACTOR  0.85     // 增加平滑系数

// 全局变量
static volatile int running = 1;
static int i2c_fd = -1;
static char *backlight_path = NULL;
static int max_brightness = 255;
static pthread_mutex_t brightness_lock = PTHREAD_MUTEX_INITIALIZER;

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
    double transition_start_time;  // 改为double类型存储毫秒
    int last_written_brightness;
    int transitioning;
    double last_lux_values[10];  // 添加历史记录
    int lux_index;
    int lux_count;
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
    .lux_count = 0
};

// 信号处理
void signal_handler(int sig) {
    syslog(LOG_INFO, "收到退出信号 %d", sig);
    running = 0;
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
    
    // 配置OPT3001
    if (i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_CONT_MODE) < 0) {
        close(i2c_fd);
        return -1;
    }
    
    usleep(100000); // 100ms延迟
    
    // 读取设备ID验证
    uint16_t device_id = i2c_read_word(i2c_fd, OPT3001_REG_DEVICE_ID);
    syslog(LOG_INFO, "OPT3001设备ID: 0x%04X", device_id);
    
    return 0;
}

// 读取光照度
double read_lux(void) {
    uint16_t raw = i2c_read_word(i2c_fd, OPT3001_REG_RESULT);
    
    // 提取指数和尾数
    int exponent = (raw & 0xF000) >> 12;
    int mantissa = raw & 0x0FFF;
    
    // 计算lux值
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

// 查找背光设备
int find_backlight(void) {
    DIR *dir;
    struct dirent *ent;
    char path[256];
    
    dir = opendir("/sys/class/backlight");
    if (dir == NULL) {
        syslog(LOG_ERR, "无法打开背光目录");
        return -1;
    }
    
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        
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
            
            syslog(LOG_INFO, "找到背光设备: %s, 最大亮度: %d, 当前亮度: %.1f%%", 
                   backlight_path, max_brightness, current);
            closedir(dir);
            return 0;
        }
    }
    
    closedir(dir);
    syslog(LOG_ERR, "未找到背光设备");
    return -1;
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

// 改进的光照度平滑
double smooth_lux_advanced(double new_lux) {
    // 添加到历史记录
    state.last_lux_values[state.lux_index] = new_lux;
    state.lux_index = (state.lux_index + 1) % 10;
    if (state.lux_count < 10) state.lux_count++;
    
    // 计算加权平均，最新的值权重更高
    double weighted_sum = 0;
    double weight_total = 0;
    
    for (int i = 0; i < state.lux_count; i++) {
        int idx = (state.lux_index - 1 - i + 10) % 10;
        double weight = exp(-i * 0.3);  // 指数衰减权重
        weighted_sum += state.last_lux_values[idx] * weight;
        weight_total += weight;
    }
    
    return weighted_sum / weight_total;
}

// 过渡线程
void *transition_thread(void *arg) {
    struct timespec req = {0, 1000000000 / TRANSITION_FPS}; // 纳秒
    
    while (running) {
        pthread_mutex_lock(&brightness_lock);
        
        // 检查是否需要开始新的过渡
        double diff = fabs(state.target_brightness - state.current_brightness);
        if (diff > BRIGHTNESS_DEADZONE) {
            if (!state.transitioning) {
                state.transitioning = 1;
                state.transition_start_time = get_time_ms();
                state.transition_start_brightness = state.current_brightness;
                syslog(LOG_DEBUG, "开始平滑过渡: %.2f%% -> %.2f%% (差异: %.2f%%)", 
                       state.current_brightness, state.target_brightness, diff);
            }
        }
        
        // 执行过渡
        if (state.transitioning) {
            double elapsed_ms = get_time_ms() - state.transition_start_time;
            double progress = fmin(elapsed_ms / (TRANSITION_TIME * 1000.0), 1.0);
            
            // 使用正弦缓动函数，更平滑
            double eased_progress = ease_in_out_sine(progress);
            
            // 计算当前亮度
            double new_brightness = state.transition_start_brightness + 
                (state.target_brightness - state.transition_start_brightness) * eased_progress;
            
            // 只有变化超过0.1%才更新
            if (fabs(new_brightness - state.current_brightness) > 0.1) {
                state.current_brightness = new_brightness;
                set_brightness(state.current_brightness);
            }
            
            // 检查是否完成过渡
            if (progress >= 1.0) {
                state.current_brightness = state.target_brightness;
                state.transitioning = 0;
                syslog(LOG_DEBUG, "过渡完成: %.2f%%", state.current_brightness);
            }
        }
        
        pthread_mutex_unlock(&brightness_lock);
        nanosleep(&req, NULL);
    }
    
    return NULL;
}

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
    if (init_opt3001() < 0) {
        syslog(LOG_ERR, "初始化OPT3001失败");
        return 1;
    }
    
    if (find_backlight() < 0) {
        syslog(LOG_ERR, "查找背光设备失败");
        close(i2c_fd);
        return 1;
    }
    
    // 创建过渡线程
    pthread_t tid;
    if (pthread_create(&tid, NULL, transition_thread, NULL) != 0) {
        syslog(LOG_ERR, "创建过渡线程失败");
        close(i2c_fd);
        return 1;
    }
    
    syslog(LOG_INFO, "OPT3001亮度控制服务已启动");
    
    // 主循环
    while (running) {
        double lux = read_lux();
        double smoothed = smooth_lux_advanced(lux);
        
        // 计算新的目标亮度
        double new_target = calculate_brightness(smoothed);
        
        pthread_mutex_lock(&brightness_lock);
        // 只有变化超过死区才更新目标
        if (fabs(new_target - state.target_brightness) > BRIGHTNESS_DEADZONE) {
            state.target_brightness = new_target;
            // 重置过渡，让它重新开始
            state.transitioning = 0;
            syslog(LOG_INFO, "光照度: %.1f lux (平滑: %.1f), 目标亮度: %.1f%%", 
                   lux, smoothed, new_target);
        }
        pthread_mutex_unlock(&brightness_lock);
        
        usleep(100000); // 100ms，提高响应速度
    }
    
    // 清理
    pthread_join(tid, NULL);
    close(i2c_fd);
    free(backlight_path);
    closelog();
    
    return 0;
}