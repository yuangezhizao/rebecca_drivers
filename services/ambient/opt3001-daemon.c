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
#define OPT3001_REG_MANUFACTURER_ID 0x7E
#define OPT3001_REG_DEVICE_ID       0x7F

// 配置值
#define OPT3001_CONFIG_CONT_MODE    0xC610  // 连续模式 (100ms), 无中断

#define DEFAULT_I2C_BUS     1
#define DEFAULT_I2C_ADDR    0x44
#define MIN_LUX            10.0
#define MAX_LUX            10000.0
#define MIN_BRIGHTNESS     10.0
#define MAX_BRIGHTNESS     100.0
#define TRANSITION_TIME    2.0   
#define TRANSITION_FPS     60    
#define BRIGHTNESS_DEADZONE 0.5  
#define POLLING_INTERVAL_MS 100 // 轮询间隔 (毫秒)

// 状态机定义
typedef enum {
    STATE_STARTUP,
    STATE_STABLE,
    STATE_SHUTDOWN,
    STATE_ERROR
} daemon_state_t;

// 全局变量
static volatile int running = 1;
static volatile daemon_state_t current_state = STATE_STARTUP;
static int i2c_fd = -1;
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
    double last_lux_values[10];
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
    .lux_index = 0,
    .lux_count = 0,
};

// 函数声明
void signal_handler(int sig);
int i2c_write_word(int fd, uint8_t reg, uint16_t value);
uint16_t i2c_read_word(int fd, uint8_t reg);
void process_lux_change(double lux);
int init_opt3001(void);
double read_lux(void);
int find_backlight(void);
int set_brightness(double brightness_percent);
double ease_in_out_sine(double t);
double calculate_brightness(double lux);
double smooth_lux(double new_lux);
void *transition_thread(void *arg);

// 信号处理
void signal_handler(int sig) {
    syslog(LOG_INFO, "收到退出信号 %d，准备关闭...", sig);
    running = 0;
    current_state = STATE_SHUTDOWN;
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

// 统一处理光照度变化
void process_lux_change(double lux) {
    double smoothed = smooth_lux(lux);
    double new_target = calculate_brightness(smoothed);
    
    pthread_mutex_lock(&brightness_lock);
    if (fabs(new_target - state.target_brightness) > BRIGHTNESS_DEADZONE) {
        state.target_brightness = new_target;
        syslog(LOG_INFO, "[轮询] 光照: %.1f (平滑: %.1f) -> 新目标亮度: %.1f%%", 
               lux, smoothed, new_target);
        pthread_cond_signal(&brightness_cond);
    }
    pthread_mutex_unlock(&brightness_lock);
}

// 初始化OPT3001
int init_opt3001(void) {
    char filename[20];
    snprintf(filename, 19, "/dev/i2c-%d", DEFAULT_I2C_BUS);
    i2c_fd = open(filename, O_RDWR);
    if (i2c_fd < 0) {
        syslog(LOG_ERR, "无法打开I2C设备 %s: %s", filename, strerror(errno));
        return -1;
    }
    
    if (ioctl(i2c_fd, I2C_SLAVE, DEFAULT_I2C_ADDR) < 0) {
        syslog(LOG_ERR, "无法设置I2C地址 0x%x: %s", DEFAULT_I2C_ADDR, strerror(errno));
        close(i2c_fd);
        i2c_fd = -1;
        return -1;
    }
    
    uint16_t device_id = i2c_read_word(i2c_fd, OPT3001_REG_DEVICE_ID);
    if (device_id == 0) { // 读取失败
        syslog(LOG_ERR, "无法读取OPT3001设备ID，请检查连接和I2C地址");
        close(i2c_fd);
        i2c_fd = -1;
        return -1;
    }
    syslog(LOG_INFO, "OPT3001设备ID: 0x%04X", device_id);
    
    // 配置为连续转换模式
    i2c_write_word(i2c_fd, OPT3001_REG_CONFIG, OPT3001_CONFIG_CONT_MODE);
    usleep(200000); // 等待第一次转换完成
    
    double initial_lux = read_lux();
    state.smoothed_lux = initial_lux;
    syslog(LOG_INFO, "初始光照度: %.1f lux", initial_lux);
    
    double initial_brightness = calculate_brightness(initial_lux);
    syslog(LOG_INFO, "设置初始亮度: %.1f%%", initial_brightness);
    
    state.current_brightness = initial_brightness;
    state.target_brightness = initial_brightness;
    set_brightness(initial_brightness);
    
    return 0;
}

// 读取光照度
double read_lux(void) {
    uint16_t raw = i2c_read_word(i2c_fd, OPT3001_REG_RESULT);
    int exponent = (raw & 0xF000) >> 12;
    int mantissa = raw & 0x0FFF;
    return 0.01 * pow(2, exponent) * mantissa;
}

// 查找背光设备
int find_backlight(void) {
    DIR *dir = opendir("/sys/class/backlight");
    if (dir == NULL) {
        syslog(LOG_ERR, "无法打开/sys/class/backlight目录");
        return -1;
    }
    
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        
        if (strstr(ent->d_name, "dsi") != NULL) {
            char path[512];
            snprintf(path, sizeof(path), "/sys/class/backlight/%s", ent->d_name);
            backlight_path = strdup(path);
            
            char max_path[512];
            snprintf(max_path, sizeof(max_path), "%s/max_brightness", backlight_path);
            
            FILE *fp = fopen(max_path, "r");
            if (fp) {
                fscanf(fp, "%d", &max_brightness);
                fclose(fp);
                syslog(LOG_INFO, "找到DSI背光设备: %s, 最大亮度: %d", backlight_path, max_brightness);
                closedir(dir);
                return 0;
            }
        }
    }
    closedir(dir);
    syslog(LOG_ERR, "未找到DSI背光设备");
    return -1;
}

// 设置屏幕亮度
int set_brightness(double brightness_percent) {
    int brightness_value = (int)round(max_brightness * brightness_percent / 100.0);
    brightness_value = brightness_value < 0 ? 0 : (brightness_value > max_brightness ? max_brightness : brightness_value);
    
    if (brightness_value == state.last_written_brightness) {
        return 0;
    }
    
    char brightness_path_str[512];
    snprintf(brightness_path_str, sizeof(brightness_path_str), "%s/brightness", backlight_path);
    
    FILE *fp = fopen(brightness_path_str, "w");
    if (fp == NULL) {
        syslog(LOG_ERR, "无法写入亮度文件 %s: %s", brightness_path_str, strerror(errno));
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
    if (lux <= MIN_LUX) return MIN_BRIGHTNESS;
    if (lux >= MAX_LUX) return MAX_BRIGHTNESS;
    
    double log_lux = log10(lux);
    double log_min = log10(MIN_LUX);
    double log_max = log10(MAX_LUX);
    
    double normalized = (log_lux - log_min) / (log_max - log_min);
    return MIN_BRIGHTNESS + (MAX_BRIGHTNESS - MIN_BRIGHTNESS) * normalized;
}

// 光照度平滑
double smooth_lux(double new_lux) {
    state.last_lux_values[state.lux_index] = new_lux;
    state.lux_index = (state.lux_index + 1) % 10;
    if (state.lux_count < 10) state.lux_count++;
    
    double sum = 0;
    for (int i = 0; i < state.lux_count; i++) {
        sum += state.last_lux_values[i];
    }
    state.smoothed_lux = sum / state.lux_count;
    return state.smoothed_lux;
}

// 过渡线程
void *transition_thread(void *arg) {
    struct timespec req = {0, 1000000000 / TRANSITION_FPS};
    double transition_start_time = 0;

    while (running) {
        pthread_mutex_lock(&brightness_lock);
        
        while (running && fabs(state.target_brightness - state.current_brightness) < BRIGHTNESS_DEADZONE) {
            transition_start_time = 0; // 重置过渡
            pthread_cond_wait(&brightness_cond, &brightness_lock);
        }
        
        if (!running) {
            pthread_mutex_unlock(&brightness_lock);
            break;
        }

        if (transition_start_time == 0) {
            transition_start_time = get_time_ms();
            state.transition_start_brightness = state.current_brightness;
            syslog(LOG_DEBUG, "开始过渡: %.2f%% -> %.2f%%", state.current_brightness, state.target_brightness);
        }
        
        double elapsed = (get_time_ms() - transition_start_time) / 1000.0;
        double progress = fmin(elapsed / TRANSITION_TIME, 1.0);
        double eased_progress = ease_in_out_sine(progress);
        
        state.current_brightness = state.transition_start_brightness + 
            (state.target_brightness - state.transition_start_brightness) * eased_progress;
        
        set_brightness(state.current_brightness);
        
        if (progress >= 1.0) {
            state.current_brightness = state.target_brightness;
            transition_start_time = 0;
            syslog(LOG_DEBUG, "过渡完成: %.2f%%", state.current_brightness);
        }
        
        pthread_mutex_unlock(&brightness_lock);
        nanosleep(&req, NULL);
    }
    return NULL;
}

// 主函数
int main(int argc, char *argv[]) {
    int quiet = 0;
    int verbose = 0;
    
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-q") == 0 || strcmp(argv[i], "--quiet") == 0) quiet = 1;
        else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) verbose = 1;
    }
    
    int log_level = quiet ? LOG_ERR : (verbose ? LOG_DEBUG : LOG_INFO);
    openlog("opt3001-daemon", LOG_PID | LOG_CONS, LOG_DAEMON);
    setlogmask(LOG_UPTO(log_level));
    
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    
    pthread_t tid = 0;
    int exit_code = 0;

    while (running) {
        switch (current_state) {
            case STATE_STARTUP:
                syslog(LOG_INFO, "状态: STARTUP - 服务正在启动...");
                if (find_backlight() < 0 || init_opt3001() < 0) {
                    current_state = STATE_ERROR;
                    break;
                }
                if (pthread_create(&tid, NULL, transition_thread, NULL) != 0) {
                    syslog(LOG_ERR, "创建亮度过渡线程失败");
                    current_state = STATE_ERROR;
                    break;
                }
                syslog(LOG_INFO, "服务启动成功，进入稳定运行状态。");
                current_state = STATE_STABLE;
                break;

            case STATE_STABLE:
                {
                    double lux = read_lux();
                    process_lux_change(lux);
                    usleep(POLLING_INTERVAL_MS * 1000);
                }
                break;

            case STATE_SHUTDOWN:
                syslog(LOG_INFO, "状态: SHUTDOWN - 正在关闭服务...");
                running = 0; // 确保循环会退出
                break;

            case STATE_ERROR:
                syslog(LOG_ERR, "状态: ERROR - 发生严重错误，服务将退出。");
                running = 0;
                exit_code = 1;
                break;
        }
    }
    
    // 清理
    syslog(LOG_INFO, "开始清理资源...");
    if (tid != 0) {
        pthread_cond_broadcast(&brightness_cond);
        pthread_join(tid, NULL);
        syslog(LOG_INFO, "过渡线程已停止。");
    }
    pthread_cond_destroy(&brightness_cond);
    pthread_mutex_destroy(&brightness_lock);
    if (i2c_fd >= 0) close(i2c_fd);
    if (backlight_path) free(backlight_path);
    
    syslog(LOG_INFO, "服务已关闭。");
    closelog();
    
    return exit_code;
}