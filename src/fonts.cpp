// 字体 VLW 数据统一在本编译单元定义一次。
// 之前每个包含 font_*.h 的 .cpp 都会各自生成一份副本（font_small_20 有 7 份），
// 白白占用约 760KB Flash。头文件现在只保留 extern 声明。
#include <Arduino.h>

#define FONT_SMALL_20_DEFINE
#define FONT_MEDIUM_32_DEFINE
#define FONT_LARGE_72_DEFINE
#define FONT_BIG_16_DEFINE
#define FONT_SMALL_13_DEFINE

#include "font_small_20.h"
#include "font_medium_32.h"
#include "font_large_72.h"
#include "font_big_16.h"
#include "font_small_13.h"
