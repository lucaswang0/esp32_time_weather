#include "TempPage.h"
#include "DisplayManager.h"
#include "WeatherManager.h"
#include "AHT20BMP280Sensor.h"
#include "WiFiManager.h"
#include "cal_almanac.h"
#include <esp_log.h>

static const char* TAG = "TempPage";

TempPage::TempPage(DisplayManager& disp, WeatherManager& weather,
                   AHT20BMP280Sensor& aht20, WiFiManager& wifi)
    : _display(disp), _weather(weather), _aht20(aht20), _wifi(wifi) {
    weekdays[0] = "周日";
    weekdays[1] = "周一";
    weekdays[2] = "周二";
    weekdays[3] = "周三";
    weekdays[4] = "周四";
    weekdays[5] = "周五";
    weekdays[6] = "周六";
}

void TempPage::onEnter() {
    ESP_LOGI(TAG, "onEnter");
    _display.clearScreen();
    lastHour = -1;
    lastMinute = -1;
    lastSecond = -1;
    lastYear = -1;
    lastMonth = -1;
    lastDay = -1;
    lastWeekday = -1;
    lastCity = "";
    lastWeather = "";
    lastTemp = "";
    lastForecastValid = false;
    lastWiFiConnected = false;
    lastIndoorTemp = -1000.0f;
    lastIndoorValid = false;
    lastForecastTempMin = "";
    lastForecastTempMax = "";
    lastForecastWeatherCode = "";
    lastSunrise = "";
    lastSunset = "";
    lastMoonPhaseIcon = "";
    lastIndoorHumidity = -1000.0f;
    lastIndoorHumidityValid = false;
    lastRSSI = -1000;
    lastApparentTemp = -1000.0f;
    lastApparentHumidity = -1000.0f;

    // 原天气图标位置改为循环播放小狗动图
    _display.beginGif("/dog.gif", 200, 20, 64);
}

void TempPage::onExit() {
    _display.endGif();
}

void TempPage::updateTime(int year, int month, int day, int hour, int minute, int second, int weekday) {
    drawTime(year, month, day, hour, minute, second, weekday);
}

void TempPage::update() {
    bool forecastValid = !_weather.getForecast(0).date.isEmpty();
    drawWeather(_weather.getCity(), _weather.getWeatherText(), _weather.getTemperature(), forecastValid);

    const DailyForecast& todayForecast = _weather.getForecast(0);
    drawForecast(todayForecast.tempMin, todayForecast.tempMax, todayForecast.textDay.length() > 0 ? _weather.getWeatherCode() : "");

    drawSunMoon(todayForecast.sunrise, todayForecast.sunset, todayForecast.moonPhaseIcon);

    if (forecastValid && _weather.getTemperature().length() > 0) {
        float temp = _weather.getTemperature().toFloat();
        float humi = todayForecast.humidity.length() > 0 ? todayForecast.humidity.toFloat() : _aht20.getHumidity();
        float apparent = calcApparentTemperature(temp, humi);
        drawApparentTemp(apparent, humi);
    }

    drawIndoorTemp(_aht20.getTemperature(), _aht20.isValid());
    drawIndoorHumidity(_aht20.getHumidity(), _aht20.isValid());
    drawWiFiStatus(_wifi.isConnected());

    _display.updateGif();
}

void TempPage::drawTime(int year, int month, int day, int hour, int minute, int second, int weekday) {
    if (lastHour != hour || lastMinute != minute) {
        lastHour = hour;
        lastMinute = minute;
        
        char timeStr[10];
        sprintf(timeStr, "%02d:%02d", hour, minute);
        _display.drawTextWithTransparentBgFont(timeStr, 0, 40, COLOR_WHITE, font_large_72);
    }
    
    if (lastSecond != second) {
        lastSecond = second;
        
        char secStr[5];
        sprintf(secStr, "%02d", second);
        _display.drawTextWithTransparentBgFont(secStr, 78, 28, COLOR_WHITE, font_small_20);
    }
    
    if (lastYear != year || lastMonth != month || lastDay != day) {
        lastYear = year;
        lastMonth = month;
        lastDay = day;
        lastWeekday = weekday;

        char dateStr[20];
        sprintf(dateStr, "%04d.%02d.%02d %s", year, month, day, weekdays[weekday]);
        ESP_LOGI(TAG, "DATE draw at 0,150 = %s", dateStr);
        _display.drawTextWithTransparentBgFont(dateStr, 0, 106, COLOR_WHITE, font_small_20);

        // 顶部空白区显示农历与当日节气；尾部补空格到固定宽度以清除前一日残留。
        cal_date today = {year, month, day};
        cal_lunar lunar;
        char lunarText[64] = "";
        char termText[16] = "";
        if (cal_lunar_from_solar(&today, &lunar)) {
            cal_lunar_text(&lunar, lunarText, sizeof(lunarText));
            int termIndex = cal_solar_term_index(&today);
            if (termIndex >= 0) {
                snprintf(termText, sizeof(termText), "%s", cal_solar_term_name(termIndex));
            }
        }

        TFT_eSPI& tft = _display.getTFT();
        tft.loadFont(font_small_20);
        while (tft.textWidth(lunarText) < 120 && strlen(lunarText) < sizeof(lunarText) - 2) {
            strcat(lunarText, " ");
        }
        while (tft.textWidth(termText) < 40 && strlen(termText) < sizeof(termText) - 2) {
            strcat(termText, " ");
        }
        tft.unloadFont();

        _display.drawTextWithTransparentBgFont(lunarText, 100, 0, COLOR_WHITE, font_small_20);
        _display.drawTextWithTransparentBgFont(termText, 230, 0, COLOR_GOLD_WARM, font_small_20);
    }
}

void TempPage::drawWeather(const String& city, const String& weather, const String& temp, bool forecastValid) {
    if (lastCity != city) {
        ESP_LOGI(TAG, "城市变更: %s", city.c_str());
        lastCity = city;
        
        String cityStr = city.length() > 0 ? city : "--";
        _display.drawTextWithTransparentBg(cityStr.c_str(), 0, 10, COLOR_WHITE);
    }
    
    if (lastWeather != weather || lastForecastValid != forecastValid) {
        ESP_LOGI(TAG, "天气文字变更: %s | 预报有效: %s", weather.c_str(), forecastValid ? "是" : "否");
        lastWeather = weather;
        lastForecastValid = forecastValid;
        
        String weatherStr = weather.length() > 0 ? weather : "--";
        _display.drawTextWithTransparentBg(weatherStr.c_str(), 270, 60, COLOR_WHITE);
        
        TFT_eSPI& tft = _display.getTFT();
        tft.loadFont(font_small_20);
        int weatherWidth = tft.textWidth(weatherStr);
        int weatherHeight = tft.fontHeight();
        tft.unloadFont();
        
        int circleX = 290;  // + weatherWidth + 6;
        int circleY = 40;  // + weatherHeight / 2;
        uint16_t circleColor = forecastValid ? COLOR_GREEN : COLOR_GOLD_WARM;
        tft.fillCircle(circleX, circleY, 5, circleColor);
    }
    
    if (lastTemp != temp) {
        ESP_LOGI(TAG, "温度变更: %s", temp.c_str());
        lastTemp = temp;
        
        char tempStr[16];
        // 检查是否为空或无效值
        if (temp.isEmpty() || temp == "--" || temp == "N/A" || temp == "null") {
            snprintf(tempStr, sizeof(tempStr), "外:--");
        } else {
            float val = temp.toFloat();
            snprintf(tempStr, sizeof(tempStr), "外:%.1f", val);
        }
        
        _display.drawTextWithTransparentBg(tempStr, 150, 130, COLOR_WHITE);
    }
}

void TempPage::drawForecast(const String& tempMin, const String& tempMax, const String& weatherCode) {
    if (lastForecastTempMin == tempMin && lastForecastTempMax == tempMax && lastForecastWeatherCode == weatherCode) {
        return;
    }
    lastForecastTempMin = tempMin;
    lastForecastTempMax = tempMax;
    lastForecastWeatherCode = weatherCode;
    
    float minVal = tempMin.toFloat();
    float maxVal = tempMax.toFloat();
    
    char minStr[10], maxStr[10];
    dtostrf(minVal, 0, 0, minStr);  // 宽度自动，保留1位小数
    dtostrf(maxVal, 0, 0, maxStr);
    
    String forecastStr = String(minStr) + "° - " + String(maxStr) + "°";
    
    _display.drawTextWithTransparentBgFont(forecastStr.c_str(), 190, 103, COLOR_WHITE, font_medium_32);
}

void TempPage::drawSunMoon(const String& sunrise, const String& sunset, const String& moonPhaseIcon) {
    if (lastSunrise == sunrise && lastSunset == sunset && lastMoonPhaseIcon == moonPhaseIcon) {
        return;
    }
    lastSunrise = sunrise;
    lastSunset = sunset;
    lastMoonPhaseIcon = moonPhaseIcon;

    String sunStr = sunrise.length() > 0 ? ("日出:" + sunrise) : "日出--";
    _display.drawTextWithTransparentBg(sunStr.c_str(), 0, 130, COLOR_WHITE);

    String moonStr = sunset.length() > 0 ? ("日落:" + sunset) : "日落--";
    _display.drawTextWithTransparentBg(moonStr.c_str(), 0, 150, COLOR_WHITE);

    // 月相图标：日出日落右边，与"日出"行垂直居中
    if (moonPhaseIcon.length() > 0) {
        // 复用 drawWeatherIcon 全部默认参数：/icon_<code>.png，失败回退 /icon_999.png
        // 32×32 图标（与 weather icon 64×64 区分），位置 (95, 100)
        // 实际区域 95-127 / 100-132，不与 (0,105) 日出文字、(0,126) 日落文字、(225,126) 体感温度冲突
        _display.drawWeatherIcon(100, 124, moonPhaseIcon);
    }
}

void TempPage::drawIndoorTemp(float temp, bool valid) {
    float prevTemp = lastIndoorTemp;
    bool prevValid = lastIndoorValid;
    
    if (valid) {
        lastIndoorTemp = temp;
    }
    lastIndoorValid = valid;

    if (prevTemp == lastIndoorTemp && prevValid == lastIndoorValid) {
        return;
    }

    if (lastIndoorValid) {
        char tempStr[20];
        sprintf(tempStr, "内:%.1f°", lastIndoorTemp);
        _display.drawTextWithTransparentBg(tempStr, 150, 150, COLOR_WHITE);
    } else {
        _display.drawTextWithTransparentBg("内:--", 150, 150, COLOR_WHITE);
    }
}

void TempPage::drawIndoorHumidity(float humidity, bool valid) {
    float prevHumidity = lastIndoorHumidity;
    bool prevValid = lastIndoorHumidityValid;
    
    if (valid) {
        lastIndoorHumidity = humidity;
    }
    lastIndoorHumidityValid = valid;

    if (prevHumidity == lastIndoorHumidity && prevValid == lastIndoorHumidityValid) {
        return;
    }

    if (lastIndoorHumidityValid) {
        String humStr = "湿:" + String(lastIndoorHumidity, 1) + "%";
        _display.drawTextWithTransparentBg(humStr.c_str(), 225, 150, COLOR_WHITE);
    } else {
        _display.drawTextWithTransparentBg("湿:--%", 225, 150, COLOR_WHITE);
    }
}

void TempPage::drawWiFiStatus(bool connected) {
    int rssi = WiFi.RSSI();
    const int RSSI_HYSTERESIS = 2;
    bool changed = (lastWiFiConnected != connected);
    if (!changed && connected) {
        changed = (abs(rssi - (int)lastRSSI) >= RSSI_HYSTERESIS);
    }
    if (changed) {
        lastWiFiConnected = connected;
        lastRSSI = rssi;

        TFT_eSPI& tft = _display.getTFT();
        if (!connected) {
            _display.drawTextWithTransparentBgFont("--", 280, 3, COLOR_GRAY_DARK, font_small_20);
        } else {
            // 4 格信号条：2px 宽 + 1px 间距，高度 4/7/10/13，底对齐 y=16
            const int barW = 2;
            const int barGap = 1;
            const int baseY = 16;
            const int heights[4] = {4, 7, 10, 13};
            const int startX = 288;

            // 按 RSSI 决定激活格数与激活色（与原阈值/配色保持一致）
            int activeBars;
            uint16_t activeColor;
            if (rssi >= -55) {
                activeBars = 4; activeColor = COLOR_GREEN;
            } else if (rssi >= -65) {
                activeBars = 3; activeColor = COLOR_CYAN;
            } else if (rssi >= -75) {
                activeBars = 2; activeColor = COLOR_ORANGE_YELLOW;
            } else if (rssi >= -85) {
                activeBars = 1; activeColor = COLOR_ORANGE_RED;
            } else {
                activeBars = 1; activeColor = COLOR_RED;
            }

            for (int i = 0; i < 4; i++) {
                int x = startX + i * (barW + barGap);
                int h = heights[i];
                int y = baseY - h;
                uint16_t color = (i < activeBars) ? activeColor : COLOR_GRAY_DARK;
                tft.fillRect(x, y, barW, h, color);
            }
        }
    }
}

float TempPage::calcApparentTemperature(float temp, float humidity) {
    if (temp < 10) return temp;
    
    float e = humidity / 100.0 * 6.105 * exp(17.27 * temp / (237.7 + temp));
    float apparent = temp + 0.33 * e - 0.70 * 0 - 4.0;
    return apparent;
}

void TempPage::drawApparentTemp(float apparentTemp, float humidity) {
    if (lastApparentTemp == apparentTemp && lastApparentHumidity == humidity) {
        return;
    }
    lastApparentTemp = apparentTemp;
    lastApparentHumidity = humidity;
    
    char comfort[16];
    if (apparentTemp >= 30) {
        strcpy(comfort, "热");
    } else if (apparentTemp >= 25) {
        strcpy(comfort, "暖");
    } else if (apparentTemp >= 18 && apparentTemp <= 24 && humidity >= 40 && humidity <= 60) {
        strcpy(comfort, "舒");
    } else if (humidity >= 70) {
        strcpy(comfort, "湿");
    } else if (humidity <= 30) {
        strcpy(comfort, "干");
    } else if (apparentTemp <= 10) {
        strcpy(comfort, "冷");
    } else {
        strcpy(comfort, "-");
    }
    
    char tempStr[32];
    // sprintf(tempStr, "体:%.1f°%s", apparentTemp, comfort);
    sprintf(tempStr, "体:%.1f°", apparentTemp);
    _display.drawTextWithTransparentBg(tempStr, 225, 130, COLOR_WHITE);
}
