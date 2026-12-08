#include "DisplayManager.h"
#include <esp_log.h>
#include <LittleFS.h>
#include <AnimatedGIF.h>

static const char* TAG = "Display";

static const uint16_t* bgSource = nullptr;
static int currentBgIndex = 0;

DisplayManager::DisplayManager() : lastBgDay(-1) {}

void DisplayManager::init() {
    ESP_LOGI(TAG, "初始化显示屏...");

    tft.init();
    tft.setRotation(1);
    tft.fillScreen(0x0000);
    delay(100);

    if (lastBgDay > 0) {
        int today = lastBgDay;
        randomSeed(today);
        currentBgIndex = random(1, 6);
        ESP_LOGI(TAG, "Time synced, selecting background for day %d: bg%d", today, currentBgIndex);
    } else {
        currentBgIndex = 1;
        ESP_LOGI(TAG, "Time not synced yet, using temporary background: bg1");
    }
    bgSource = getBackgroundByIndex(currentBgIndex);

    // 整屏一次推送，由 TFT_eSPI 发送时做字节交换，省掉 170 次窗口设置和 CPU 端逐像素 bswap
    tft.setSwapBytes(true);
    tft.startWrite();
    tft.pushImage(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, bgSource);
    tft.endWrite();
    tft.setSwapBytes(false);
    ESP_LOGI(TAG, "Background image loaded successfully (from PROGMEM)");
    
    tft.setTextDatum(TL_DATUM);
    // 左边区域
    drawTextWithTransparentBgFont("City", 0, 10, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("12:23", 0, 40, COLOR_WHITE, font_large_72);
    drawTextWithTransparentBgFont("56", 78, 28, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("1999.11.22 周日", 0, 106, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("日出:12:34", 0, 130, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("日落:23:45", 0, 150, COLOR_WHITE, font_small_20);
    // 右边区域
    drawTextWithTransparentBgFont("-88", 285, 3, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("风雨", 270, 40, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("11° - 22°", 190, 95, COLOR_WHITE, font_medium_32);
    drawTextWithTransparentBgFont("外:18°", 150, 130, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("内:28°", 150, 150, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("体:18°", 225, 130, COLOR_WHITE, font_small_20);
    drawTextWithTransparentBgFont("湿:88%", 225, 150, COLOR_WHITE, font_small_20);

    ESP_LOGI(TAG, "显示屏初始化完成");
}

void DisplayManager::clearScreen() {
    ESP_LOGI(TAG, "栈高水位: %d", uxTaskGetStackHighWaterMark(NULL));

    int today = -1;
    time_t now = time(NULL);
    if (now > 0) {
        struct tm timeinfo;
        localtime_r(&now, &timeinfo);
        today = timeinfo.tm_yday;
    }
    
    if (today > 0 && today != lastBgDay) {
        lastBgDay = today;
        randomSeed(today);
        currentBgIndex = random(1, 10);
        bgSource = getBackgroundByIndex(currentBgIndex);
        ESP_LOGI(TAG, "Day changed (%d), selecting new background: bg%d", today, currentBgIndex);
    }
    
    if (bgSource == nullptr) {
        currentBgIndex = 1;
        bgSource = getBackgroundByIndex(currentBgIndex);
    }

    // 整屏一次推送，由 TFT_eSPI 发送时做字节交换
    tft.setSwapBytes(true);
    tft.startWrite();
    tft.pushImage(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, bgSource);
    tft.endWrite();
    tft.setSwapBytes(false);
}

void DisplayManager::fillBlackScreen() {
    tft.fillRect(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, TFT_BLACK);
}

// void DisplayManager::showConnecting() {
//     tft.fillScreen(COLOR_GRAY_LIGHT);
//     tft.fillRoundRect(20, 60, 280, 50, 6, COLOR_CARD);
//     tft.loadFont(font_medium_32);
//     tft.setTextColor(COLOR_GRAY_LIGHT);
//     tft.setCursor(50, 80);
//     tft.print("正在连接WiFi...");
//     tft.unloadFont();
// }

void DisplayManager::fadeOut(int durationMs) {
    int steps = 10;
    int delayMs = durationMs / steps;
    for (int i = 0; i < steps; i++) {
        ledcWrite(BACKLIGHT_CHANNEL, (steps - i) * 255 / steps);
        delay(delayMs);
    }
    ledcWrite(BACKLIGHT_CHANNEL, 0);
}

void DisplayManager::fadeIn(int durationMs) {
    int steps = 10;
    int delayMs = durationMs / steps;
    for (int i = 0; i <= steps; i++) {
        ledcWrite(BACKLIGHT_CHANNEL, i * 255 / steps);
        delay(delayMs);
    }
}

void DisplayManager::drawTextWithBg(const char* text, int x, int y, uint16_t color) {
    drawTextWithBgFont(text, x, y, color, font_small_20);
}

void DisplayManager::drawTextWithBgFont(const char* text, int x, int y, uint16_t color, const uint8_t* font) {
    drawTextWithBgMode(text, x, y, color, font, COLOR_AUTO_FILL);
}

void DisplayManager::drawTextWithTransparentBg(const char* text, int x, int y, uint16_t color) {
    drawTextWithBgMode(text, x, y, color, font_small_20, COLOR_TRANSPARENT);
}

void DisplayManager::drawTextWithTransparentBgFont(const char* text, int x, int y, uint16_t color, const uint8_t* font) {
    drawTextWithBgMode(text, x, y, color, font, COLOR_TRANSPARENT);
}

void DisplayManager::drawTextCenterWithTransparentBgFont(const char* text, int centerX, int y, uint16_t color, const uint8_t* font) {
    tft.loadFont(font);
    int w = tft.textWidth(text);
    tft.unloadFont();

    drawTextWithTransparentBgFont(text, centerX - w / 2, y, color, font);
}

void DisplayManager::drawTextWithBgMode(const char* text, int x, int y, uint16_t color,
                                          const uint8_t* font, uint16_t bgColor) {

    TFT_eSprite spr = TFT_eSprite(&tft);

    tft.loadFont(font);
    int w = tft.textWidth(text);
    int h = tft.fontHeight();
    tft.unloadFont();

    if (w <= 0 || h <= 0) return;

    spr.createSprite(w, h);

    int bgX = x;
    int bgY = y;

    if (bgColor == COLOR_TRANSPARENT) {
        if (bgSource != nullptr) {
            int readW = w;
            int readH = h;
            int readX = bgX;
            int readY = bgY;
            if (readX < 0) { readW += readX; readX = 0; }
            if (readY < 0) { readH += readY; readY = 0; }
            if (readX + readW > SCREEN_WIDTH) readW = SCREEN_WIDTH - readX;
            if (readY + readH > SCREEN_HEIGHT) readH = SCREEN_HEIGHT - readY;
            if (readW > 0 && readH > 0) {
                spr.fillSprite(0x0001);
                for (int row = 0; row < readH; row++) {
                    int dstY = (readY - bgY) + row;
                    int dstX = readX - bgX;
                    if (dstY >= 0 && dstY < h && dstX >= 0 && dstX + readW <= w) {
                        uint16_t* dstPtr = (uint16_t*)spr.getPointer() + dstY * w + dstX;
                        const uint16_t* srcPtr = &bgSource[(readY + row) * SCREEN_WIDTH + readX];
                        for (int col = 0; col < readW; col++) {
                            dstPtr[col] = __builtin_bswap16(srcPtr[col]);
                        }
                    }
                }
            } else {
                spr.fillSprite(0x0001);
            }
        } else {
            spr.fillSprite(0x8410);
        }
    } else if (bgColor == COLOR_AUTO_FILL) {
        int readX = bgX;
        int readY = bgY;
        int readW = w;
        int readH = h;
        if (bgX < 0) { readW += bgX; readX = 0; }
        if (bgY < 0) { readH += bgY; readY = 0; }
        if (readX + readW > SCREEN_WIDTH) readW = SCREEN_WIDTH - readX;
        if (readY + readH > SCREEN_HEIGHT) readH = SCREEN_HEIGHT - readY;
        if (readW > 0 && readH > 0) {
            tft.readRect(readX, readY, readW, readH, (uint16_t*)spr.getPointer());
        } else {
            spr.fillSprite(0x0001);
        }
    } else {
        spr.fillSprite(bgColor);
    }

    spr.loadFont(font);
    spr.setTextColor(color);
    spr.setCursor(0, 0);
    spr.print(text);
    spr.unloadFont();

    spr.pushSprite(bgX, bgY);
    spr.deleteSprite();
}

void DisplayManager::drawWeatherIcon(int x, int y, const String& codeStr,
                                      const char* pathPrefix, const char* fallback) {
    // 图标已预转成 RGB565 + 1bpp 掩码的 .bin（tools/icons_png_to_rgb565.py），
    // 直接按行绘制，不再需要 45KB 的 PNG 解码器。
    if (codeStr.isEmpty()) {
        ESP_LOGI(TAG, "图标代码为空");
        return;
    }

    String iconFile = String(pathPrefix) + codeStr + ".bin";
    ESP_LOGI(TAG, "图标代码: %s, 文件: %s", codeStr.c_str(), iconFile.c_str());

    fs::File file = LittleFS.open(iconFile, FILE_READ);
    if (!file) {
        if (fallback == nullptr) {
            ESP_LOGE(TAG, "%s 打开失败，无回退配置，跳过", iconFile.c_str());
            return;
        }
        ESP_LOGW(TAG, "%s 打开失败，尝试回退 %s", iconFile.c_str(), fallback);
        iconFile = String(fallback);
        file = LittleFS.open(iconFile, FILE_READ);
        if (!file) {
            ESP_LOGE(TAG, "回退 %s 也失败", fallback);
            return;
        }
    }

    uint8_t header[4];
    if (file.read(header, sizeof(header)) != sizeof(header)) {
        file.close();
        return;
    }
    const int w = header[0] | (header[1] << 8);
    const int h = header[2] | (header[3] << 8);
    const int MAX_ICON = 64;
    if (w <= 0 || h <= 0 || w > MAX_ICON || h > MAX_ICON) {
        ESP_LOGE(TAG, "图标尺寸异常: %dx%d", w, h);
        file.close();
        return;
    }

    const int rowBytes = w * 2 + ((w + 7) >> 3);
    static uint8_t rowBuf[MAX_ICON * 2 + MAX_ICON / 8];
    static uint16_t lineBuf[MAX_ICON];

    tft.setSwapBytes(true);
    tft.startWrite();
    for (int row = 0; row < h; row++) {
        if (file.read(rowBuf, rowBytes) != rowBytes) break;
        const int dstY = y + row;
        if (dstY < 0 || dstY >= SCREEN_HEIGHT) continue;

        int c0 = 0;
        int c1 = w;
        if (x + c0 < 0) c0 = -x;
        if (x + c1 > SCREEN_WIDTH) c1 = SCREEN_WIDTH - x;
        if (c0 >= c1) continue;

        for (int col = c0; col < c1; col++) {
            const uint8_t* p = &rowBuf[col * 2];
            const bool opaque = rowBuf[w * 2 + (col >> 3)] & (0x80 >> (col & 7));
            if (opaque) {
                lineBuf[col] = (uint16_t)(p[0] | (p[1] << 8));
            } else if (bgSource != nullptr) {
                lineBuf[col] = pgm_read_word(&bgSource[dstY * SCREEN_WIDTH + x + col]);
            } else {
                lineBuf[col] = 0x0000;
            }
        }
        tft.pushImage(x + c0, dstY, c1 - c0, 1, &lineBuf[c0]);
    }
    tft.endWrite();
    tft.setSwapBytes(false);
    file.close();
}

// ==================== GIF 动图 ====================

static AnimatedGIF s_gif;
static fs::File s_gifFile;
static bool s_gifActive = false;
static uint16_t* s_gifFrame = nullptr;   // size×size 缩放缓冲
static int s_gifX = 0, s_gifY = 0, s_gifSize = 0;
static int s_gifCanvasW = 0, s_gifCanvasH = 0;
static unsigned long s_gifNextMs = 0;

static void* gifOpenCb(const char* filename, int32_t* size) {
    s_gifFile = LittleFS.open(filename, FILE_READ);
    if (!s_gifFile) {
        *size = 0;
        return nullptr;
    }
    *size = s_gifFile.size();
    return &s_gifFile;
}

static void gifCloseCb(void* handle) {
    (void)handle;
    if (s_gifFile) {
        s_gifFile.close();
    }
}

static int32_t gifReadCb(GIFFILE* page, uint8_t* buffer, int32_t length) {
    if (!s_gifFile) {
        return 0;
    }
    int32_t remain = page->iSize - page->iPos;
    if (length > remain) {
        length = remain;
    }
    if (length <= 0) {
        return 0;
    }
    int32_t n = (int32_t)s_gifFile.read(buffer, length);
    page->iPos += n;
    return n;
}

static int32_t gifSeekCb(GIFFILE* page, int32_t position) {
    if (!s_gifFile) {
        return 0;
    }
    s_gifFile.seek(position);
    page->iPos = position;
    return position;
}

// 每行回调：把源行最近邻缩放到 size 宽的目标行，透明像素保留背景
static void gifDrawCb(GIFDRAW* pDraw) {
    if (!s_gifActive || s_gifFrame == nullptr || s_gifCanvasW <= 0 || s_gifCanvasH <= 0) {
        return;
    }
    int ty = (pDraw->iY + pDraw->y) * s_gifSize / s_gifCanvasH;
    if (ty < 0 || ty >= s_gifSize) {
        return;
    }
    uint16_t* row = s_gifFrame + ty * s_gifSize;
    for (int tx = 0; tx < s_gifSize; tx++) {
        int col = tx * s_gifCanvasW / s_gifSize - pDraw->iX;
        if (col < 0 || col >= pDraw->iWidth) {
            continue;
        }
        uint8_t idx = pDraw->pPixels[col];
        if (pDraw->ucHasTransparency && idx == pDraw->ucTransparent) {
            continue;
        }
        row[tx] = pDraw->pPalette[idx];
    }
}

// 每帧开始前用背景图填充目标区域，等价于 GIF disposal=2（还原背景）
static void gifFillBackground() {
    for (int ty = 0; ty < s_gifSize; ty++) {
        int y = s_gifY + ty;
        for (int tx = 0; tx < s_gifSize; tx++) {
            int x = s_gifX + tx;
            uint16_t color = 0;
            if (bgSource != nullptr && x >= 0 && x < SCREEN_WIDTH && y >= 0 && y < SCREEN_HEIGHT) {
                color = bgSource[y * SCREEN_WIDTH + x];
            }
            s_gifFrame[ty * s_gifSize + tx] = color;
        }
    }
}

bool DisplayManager::beginGif(const char* path, int x, int y, int size) {
    endGif();
    s_gifFrame = (uint16_t*)malloc((size_t)size * size * 2);
    if (s_gifFrame == nullptr) {
        ESP_LOGE(TAG, "[GIF] 缓冲分配失败 (%d bytes)", size * size * 2);
        return false;
    }
    s_gifX = x;
    s_gifY = y;
    s_gifSize = size;

    s_gif.begin(GIF_PALETTE_RGB565_LE);
    if (!s_gif.open(path, gifOpenCb, gifCloseCb, gifReadCb, gifSeekCb, gifDrawCb)) {
        ESP_LOGE(TAG, "[GIF] 打开失败: %s", path);
        endGif();
        return false;
    }
    s_gifCanvasW = s_gif.getCanvasWidth();
    s_gifCanvasH = s_gif.getCanvasHeight();
    s_gifActive = true;
    s_gifNextMs = 0;   // 下一轮 update 立即画首帧
    ESP_LOGI(TAG, "[GIF] 已加载 %s (%dx%d -> %dx%d)", path, s_gifCanvasW, s_gifCanvasH, size, size);
    return true;
}

void DisplayManager::updateGif() {
    if (!s_gifActive || millis() < s_gifNextMs) {
        return;
    }
    gifFillBackground();
    int delayMs = 100;
    if (s_gif.playFrame(false, &delayMs) < 0) {
        ESP_LOGW(TAG, "[GIF] 解码失败: %d", s_gif.getLastError());
        s_gifNextMs = millis() + 1000;
        return;
    }
    tft.setSwapBytes(true);
    tft.pushImage(s_gifX, s_gifY, s_gifSize, s_gifSize, s_gifFrame);
    tft.setSwapBytes(false);
    s_gifNextMs = millis() + (delayMs > 0 ? delayMs : 100);
}

void DisplayManager::endGif() {
    if (s_gifActive) {
        s_gif.close();
        s_gifActive = false;
    }
    if (s_gifFrame != nullptr) {
        free(s_gifFrame);
        s_gifFrame = nullptr;
    }
}

static float calcAltitudeFromPressure(float pressure) {
    if (pressure <= 0) return 0;
    return 44330.0f * (1.0f - powf(pressure / 1013.25f, 0.190284f));
}
