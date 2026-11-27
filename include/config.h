#ifndef CONFIG_H
#define CONFIG_H

// ==================== 板型选择 ====================
// #define BOARD_ESP32_C3_DEVKITM_1
#define BOARD_AIRM2M_CORE_ESP32C3

// ==================== 引脚配置 ====================
#ifdef BOARD_ESP32_C3_DEVKITM_1
    #define PIN_TFT_CS      0
    #define PIN_TFT_DC      1
    #define PIN_TFT_RST     2
    #define PIN_TFT_MOSI    3
    #define PIN_TFT_SCLK    4
    #define PIN_TFT_BL      5
    #define PIN_TOUCH       -1
    #define PIN_BUZZER      -1
    #define PIN_LED_D4      8
    #define PIN_LED_D5      -1
    #define PIN_DHT11       9
    

#elif defined(BOARD_AIRM2M_CORE_ESP32C3)
    #define PIN_TFT_CS      0
    #define PIN_TFT_DC      1
    #define PIN_TFT_RST     2
    #define PIN_TFT_MOSI    3
    #define PIN_TFT_SCLK    4
    #define PIN_TFT_BL      5
    #define PIN_TOUCH       10
    #define PIN_BUZZER      8
    #define PIN_LED_D4      12
    #define PIN_LED_D5      13
    #define PIN_I2C_SDA     7 // AHT20+BMP280
    #define PIN_I2C_SCL     6  // AHT20+BMP280


#else
    #error "请在 config.h 中选择板型"

#endif

// ==================== 显示屏配置 ====================
// TFT_eSPI 驱动参数统一写在这里。TFT_eSPI 库单独编译、不会主动包含本文件，
// 由 platformio.ini 的 `-include config.h` 强制让每个编译单元先包含它。
#define USER_SETUP_LOADED 1
#define ST7789_DRIVER     1
#define TFT_WIDTH         170
#define TFT_HEIGHT        320
// 引脚由上面的 PIN_TFT_* 派生，保证只有一处引脚定义
#define TFT_CS            PIN_TFT_CS
#define TFT_DC            PIN_TFT_DC
#define TFT_RST           PIN_TFT_RST
#define TFT_MOSI          PIN_TFT_MOSI
#define TFT_SCLK          PIN_TFT_SCLK
#define TFT_BL            PIN_TFT_BL
#define TOUCH_CS          -1          // TFT_eSPI 触摸关闭（触摸由 TTP223 负责）
#define SPI_FREQUENCY     60000000    // 40MHz 对 ST7789 稳定
#define SMOOTH_FONT       1           // loadFont() 加载 .h 字库的前提
#define LOAD_GLCD         1           // 基础备用字体，自定义字体加载失败时仍可显示
// 若屏幕红蓝颠倒，启用下一行
// #define TFT_RGB_ORDER TFT_BGR

#define SCREEN_WIDTH  320
#define SCREEN_HEIGHT 170

// ==================== Arduino loopTask 栈大小 ====================
// Arduino core main.cpp 用 `ARDUINO_LOOP_STACK_SIZE` 作为宏门槛（#ifndef），
// 不能用 CONFIG_ARDUINO_LOOP_STACK_SIZE，因为 sdkconfig.h 又 #define 它为 8192。
#define ARDUINO_LOOP_STACK_SIZE 32768

// ==================== WiFi配置 ====================
// WiFi 发射功率（单位 0.25 dBm）
// 可用范围: WIFI_POWER_MIN (-20 dBm) ~ WIFI_POWER_MAX (20 dBm)
// 44 = 11.0 dBm, 40 = 10.0 dBm, 60 = 15.0 dBm, 80 = 20.0 dBm
#define WIFI_TX_POWER_RAW 44

// ==================== 时间配置 ====================
#define GMT_OFFSET_SEC      28800
#define DAYLIGHT_OFFSET_SEC 0

// ==================== 更新间隔配置（毫秒）====================
#define WIFI_CHECK_INTERVAL      10000   // 10 秒
#define TEMP_READ_INTERVAL       5000    // 5 秒

// ==================== 背光配置 ====================
// BACKLIGHT_CHANNEL 在 main.cpp 中定义
#define BACKLIGHT_DEFAULT_LEVEL 2

// ==================== LEDC 配置 ====================
#define LEDC_CHANNEL      5
#define LEDC_BASE_FREQ    5000
#define LEDC_TIMER_BIT    10


#endif