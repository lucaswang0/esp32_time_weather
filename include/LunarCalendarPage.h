#ifndef LUNAR_CALENDAR_PAGE_H
#define LUNAR_CALENDAR_PAGE_H

#include "PageBase.h"

class DisplayManager;
class TimeManager;

/**
 * 农历月历页：每格一行「公历日 + 农历日」，6 行 × 7 列。
 * 屏幕仅 170px 高，放不下上下两行（需 216px），因此单行排布：
 * 公历 16px + 农历 13px，行高 25px 铺满整屏。
 */
class LunarCalendarPage : public PageBase {
public:
    LunarCalendarPage(DisplayManager& disp, TimeManager& time);

    void onEnter() override;
    void onExit() override {}
    void update() override;

private:
    DisplayManager& _display;
    TimeManager& _time;

    int lastYear = -1;
    int lastMonth = -1;
    int lastDay = -1;

    void drawCalendar(int year, int month, int day);
};

#endif
