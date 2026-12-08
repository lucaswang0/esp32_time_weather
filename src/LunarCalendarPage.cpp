#include "LunarCalendarPage.h"
#include <esp_log.h>
#include <stdio.h>
#include <string.h>
#include "DisplayManager.h"
#include "TimeManager.h"
#include "cal_almanac.h"
#include "font_big_16.h"
#include "font_small_13.h"

static const char* TAG = "LunarCalendarPage";

static const char* festShort2(const char* name) {
    if (strcmp(name, "龙抬头")   == 0) return "龙抬";
    if (strcmp(name, "青年节")   == 0) return "青年";
    if (strcmp(name, "建党节")   == 0) return "建党";
    if (strcmp(name, "建军节")   == 0) return "建军";
    if (strcmp(name, "教师节")   == 0) return "教师";
    if (strcmp(name, "情人节")   == 0) return "情人";
    if (strcmp(name, "妇女节")   == 0) return "妇女";
    if (strcmp(name, "植树节")   == 0) return "植树";
    if (strcmp(name, "愚人节")   == 0) return "愚人";
    if (strcmp(name, "劳动节")   == 0) return "劳动";
    if (strcmp(name, "儿童节")   == 0) return "儿童";
    if (strcmp(name, "中元节")   == 0) return "中元";
    if (strcmp(name, "重阳节")   == 0) return "重阳";
    if (strcmp(name, "腊八节")   == 0) return "腊八";
    if (strcmp(name, "圣诞节")   == 0) return "圣诞";
    if (strcmp(name, "平安夜")   == 0) return "平安";
    if (strcmp(name, "母亲节")   == 0) return "母亲";
    if (strcmp(name, "父亲节")   == 0) return "父亲";
    if (strcmp(name, "感恩节")   == 0) return "感恩";
    if (strcmp(name, "除夕")     == 0) return "除夕";
    if (strcmp(name, "春节")     == 0) return "春节";
    if (strcmp(name, "元宵")     == 0 || strcmp(name, "元宵节") == 0) return "元宵";
    if (strcmp(name, "端午")     == 0 || strcmp(name, "端午节") == 0) return "端午";
    if (strcmp(name, "七夕")     == 0 || strcmp(name, "七夕节") == 0) return "七夕";
    if (strcmp(name, "中秋")     == 0 || strcmp(name, "中秋节") == 0) return "中秋";
    if (strcmp(name, "小年")     == 0) return "小年";
    if (strcmp(name, "元旦")     == 0) return "元旦";
    if (strcmp(name, "清明")     == 0 || strcmp(name, "清明节") == 0) return "清明";
    if (strcmp(name, "国庆")     == 0 || strcmp(name, "国庆节") == 0) return "国庆";
    return name;
}

// 构造第二行：节日(2字) > 节气(2字) > 农历(初一月名/其余日名)
// 月名截断到 2 字（闰六月→闰六），保证 16px 下 < 45px
static void buildSubText(int ti, const char* festShort, const cal_lunar* lunar,
                         char* out, size_t n) {
    if (festShort && festShort[0] != '\0') { snprintf(out, n, "%s", festShort); return; }
    if (ti >= 0) { snprintf(out, n, "%s", cal_solar_term_name(ti)); return; }
    if (!lunar) { out[0] = '\0'; return; }
    char full[CAL_TEXT_MAX];
    cal_lunar_text(lunar, full, sizeof(full));
    char* yue = strstr(full, "月");
    if (lunar->day == 1) {
        snprintf(out, n, "%.6s", full);   // 2 个中文字 = 6 字节 UTF-8 → 闰六 / 八月
    } else if (yue != nullptr) {
        snprintf(out, n, "%s", yue + 3);
    } else {
        snprintf(out, n, "%s", full);
    }
}

LunarCalendarPage::LunarCalendarPage(DisplayManager& disp, TimeManager& time)
    : _display(disp), _time(time) {}

void LunarCalendarPage::onEnter() {
    ESP_LOGI(TAG, "onEnter");
    _display.clearScreen();
    lastYear = -1; lastMonth = -1; lastDay = -1;
}

void LunarCalendarPage::update() {
    int year = _time.getYear();
    int month = _time.getMonth();
    int day = _time.getDay();
    if (year == lastYear && month == lastMonth && day == lastDay) return;
    lastYear = year; lastMonth = month; lastDay = day;
    drawCalendar(year, month, day);
}

void LunarCalendarPage::drawCalendar(int year, int month, int day) {
    // 跨天/跨月重画前必须清屏，否则旧数字和高亮框会残留
    _display.clearScreen();

    // ============== 星期置顶 ==============
    static const char* weekDays[] = {"日", "一", "二", "三", "四", "五", "六"};
    for (int i = 0; i < 7; i++) {
        _display.drawTextCenterWithTransparentBgFont(weekDays[i], 20 + i * 45, 2,
                                                     (i == 0 || i == 6) ? COLOR_GOLD_WARM : TFT_WHITE,
                                                     font_big_16);
    }

    const int numDays = cal_days_in_month(year, month);
    const int firstCol = (cal_weekday(year, month, 1) + 1) % 7;

    // ============== 缓存当年 24 节气 ==============
    cal_date allTerms[CAL_TERM_NUM];
    bool haveTerms = cal_solar_terms_of_year(year, allTerms);

    // ============== 布局参数（单行、铺满 170px） ==============
    // 两行放不下：big 19px + sma 17px = 36px，6 行需 216px > 170px，
    // 所以每格只排一行「公历 16px + 农历 13px」，靠行高铺满屏幕。
    //   星期行：y=2，line_h=19 → bottom=21
    //   6 行：ROW_START=22，ROW_STEP=25 → 末行文字 top=150，bottom=169 ≤ 170 ✓
    //   行内居中：TEXT_OFF=(25-19)/2=3
    //   基线对齐：16px asc=15，13px asc=13 → SUB_OFF=2 时两者基线相同 ✓
    //   格宽：16px 两位数字(16) + 1 + 13px 两字(26) = 43 < 45 ✓
    const int ROW_START = 22;
    const int ROW_STEP  = 25;
    const int TEXT_OFF  =  3;
    const int SUB_OFF   =  2;

    char dayStr[31][5];
    char subStr[31][12];
    int  termIdx[31];
    bool isFestOrTerm[31] = {};
    bool hasSub[31] = {};
    int  centerX[31];

    // 预处理：一次性算完 31 天的数据（O(31)，含农历转换 31 次 + 节日查表 31 次）
    for (int d = 1; d <= numDays; d++) {
        int i = d - 1;
        snprintf(dayStr[i], sizeof(dayStr[i]), "%d", d);
        subStr[i][0] = '\0';
        termIdx[i] = -1;

        cal_date date = {year, month, d};

        // 节气查表（O(24) 整数比较）
        if (haveTerms) {
            for (int t = 0; t < CAL_TERM_NUM; t++) {
                if (allTerms[t].month == month && allTerms[t].day == d) { termIdx[i] = t; break; }
            }
        }

        // 节日 + 农历
        char fests[CAL_FEST_MAX][CAL_FEST_NAME_MAX];
        int fc = cal_festivals(&date, fests);
        if (fc > 0) {
            char fs[8];
            snprintf(fs, sizeof(fs), "%s", festShort2(fests[0]));
            buildSubText(termIdx[i], fs, nullptr, subStr[i], sizeof(subStr[i]));
        } else {
            cal_lunar lunar;
            if (cal_lunar_from_solar(&date, &lunar)) {
                buildSubText(termIdx[i], nullptr, &lunar, subStr[i], sizeof(subStr[i]));
            }
        }

        isFestOrTerm[i] = (termIdx[i] >= 0) || (fc > 0);
        hasSub[i] = (subStr[i][0] != '\0');

        int col = (firstCol + i) % 7;
        centerX[i] = 20 + col * 45;
    }

    TFT_eSPI& tft = _display.getTFT();

    // ============================================================ 逐格单行绘制
    for (int d = 1; d <= numDays; d++) {
        int i = d - 1;
        int col = (firstCol + i) % 7;
        int rowY = ROW_START + (firstCol + i) / 7 * ROW_STEP;
        int y = rowY + TEXT_OFF;

        bool isToday = (d == day);
        bool isWeekend = (col == 0 || col == 6);

        // 量宽度：公历(16px) + 间隔 + 农历(13px)，整体水平居中
        tft.loadFont(font_big_16);
        int wDay = tft.textWidth(dayStr[i]);
        int wSub = 0;
        int gap = 0;
        if (hasSub[i]) {
            tft.loadFont(font_small_13);
            wSub = tft.textWidth(subStr[i]);
            gap = 1;
        }
        int total = wDay + gap + wSub;
        int x0 = centerX[i] - total / 2;

        uint16_t dayColor = isToday ? TFT_WHITE
                                    : (isWeekend ? COLOR_GOLD_WARM : TFT_WHITE);
        uint16_t subColor = isToday ? (isFestOrTerm[i] ? TFT_YELLOW : TFT_WHITE)
                                    : (isFestOrTerm[i] ? COLOR_GOLD_WARM : TFT_LIGHTGREY);

        if (isToday) {
            tft.fillRoundRect(x0 - 3, rowY + 2, total + 6, 21, 3, COLOR_PRIMARY);
        }

        tft.setTextDatum(TL_DATUM);

        tft.loadFont(font_big_16);
        if (isToday) tft.setTextColor(dayColor, COLOR_PRIMARY);
        else         tft.setTextColor(dayColor);
        tft.drawString(dayStr[i], x0, y);

        if (hasSub[i]) {
            tft.loadFont(font_small_13);
            if (isToday) tft.setTextColor(subColor, COLOR_PRIMARY);
            else         tft.setTextColor(subColor);
            tft.drawString(subStr[i], x0 + wDay + gap, y + SUB_OFF);
        }

        tft.unloadFont();
    }
}
