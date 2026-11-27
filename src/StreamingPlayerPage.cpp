#include "StreamingPlayerPage.h"
#include "font_small_20.h"
#include "DisplayManager.h"
#include <lwip/sockets.h>
#include <esp_log.h>

static const char* TAG = "STREAM";

// 设备端 profiling 计数（串流诊断）
static uint32_t s_profT = 0;
static uint32_t s_profCalls = 0, s_profDataCalls = 0, s_profPackets = 0;
static uint32_t s_profUpdateUs = 0, s_profReadUs = 0, s_profRenderUs = 0;

StreamingPlayerPage::StreamingPlayerPage(DisplayManager& display)
    : _display(display), _tcpServer(SERVER_PORT) {
}

StreamingPlayerPage::~StreamingPlayerPage() {
    if (_rawBuf) {
        delete[] _rawBuf;
        _rawBuf = nullptr;
    }
    if (_tcpClient.connected()) {
        _tcpClient.stop();
    }
    _tcpServer.stop();
}

void StreamingPlayerPage::onEnter() {
    // 串流对延迟敏感：关闭 WiFi modem-sleep，避免 AP 缓存数据造成 30~130ms 锯齿延迟
    WiFi.setSleep(false);
    _state = ST_LISTENING;
    _rdPhase = 0;
    _rdPos = 0;
    _lastFrameT = 0;
    _lastConnectAttempt = 0;
    _lastClientDisconnectT = millis();
    _connectionFailureCount = 0;
    _hasConnectedOnce = false;
    _ackEnabled = false;
    _overlayVisible = false;
    _lastOverlayToggleT = 0;
    _udpAckBytes = 0;
    // UDP 像素数据通道：与 TCP 控制通道并存，每个数据报独立、可丢弃
    _udpData.begin(UDP_DATA_PORT);
    // 带级原子帧缓冲（32KB）：整带收齐后一次性 pushImage，消除带内撕裂。
    // 106KB 全帧缓冲在 C3 上容易分配失败，故按带组帧
    if (!_fb) {
        _fb = (uint16_t*)malloc(FB_CAPACITY);
        ESP_LOGI(TAG, "UDP framebuffer=%p cap=%u freeHeap=%u", _fb, (unsigned)FB_CAPACITY,
                 (unsigned)ESP.getFreeHeap());
    }
    _fbActive = false;

    if (!_rawBuf) {
        _rawBuf = new uint8_t[BUFFER_SIZE];
    }

    auto& tft = _display.getTFT();
    tft.fillScreen(TFT_BLACK);

    if (WiFi.status() != WL_CONNECTED) {
        ESP_LOGI(TAG, "No WiFi");
        _state = ST_ERROR;
        drawErrorScreen("请先连接WiFi");
        return;
    }

    // 启动 TCP Server 监听 PC 客户端连接
    _tcpServer.begin();
    _tcpServer.setNoDelay(true);
    ESP_LOGI(TAG, "TCP Server listening on port %d", SERVER_PORT);
    
    // 开始发送 UDP 广播以供 PC 自动发现
    _udp.begin(BROADCAST_PORT);
    _lastBroadcastT = 0;  // 触发首次立即发送
    ESP_LOGI(TAG, "UDP broadcast started on port %d", BROADCAST_PORT);
    drawConnectingScreen();
}

void StreamingPlayerPage::onExit() {
    // 离开串流页恢复默认省电策略
    WiFi.setSleep(true);
    if (_tcpClient.connected()) {
        _tcpClient.stop();
    }
    _tcpServer.stop();
    _udp.stop();   // 停止 UDP 广播
    _udpData.stop();
    if (_fb) {
        free(_fb);
        _fb = nullptr;
    }
    _fbActive = false;
    if (_rawBuf) {
        delete[] _rawBuf;
        _rawBuf = nullptr;
    }
    _display.clearScreen();
}

void StreamingPlayerPage::drawConnectingScreen() {
    auto& tft = _display.getTFT();
    tft.fillScreen(TFT_BLACK);

    tft.loadFont(font_small_20);
    // datum 是 TFT_eSPI 的全局状态，必须显式指定，否则会沿用上个页面留下的对齐方式
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString("等待PC客户端连接...", 80, 60);

    tft.setTextColor(COLOR_GRAY_DARK, TFT_BLACK);
    tft.drawString(WiFi.localIP().toString().c_str(), 160, 95);
    char portStr[16];
    snprintf(portStr, sizeof(portStr), "端口:%d", SERVER_PORT);
    tft.drawString(portStr, 160, 115);

    tft.setTextColor(COLOR_GRAY_MID, TFT_BLACK);
    tft.drawString("触摸返回", 160, 146);

    tft.unloadFont();
}

void StreamingPlayerPage::drawErrorScreen(const char* msg) {
    auto& tft = _display.getTFT();
    tft.fillScreen(TFT_BLACK);

    tft.loadFont(font_small_20);
    tft.setTextDatum(TC_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString(msg, 160, 70);

    tft.setTextColor(COLOR_GRAY_MID, TFT_BLACK);
    tft.drawString("双击重试", 160, 146);

    tft.setTextDatum(TL_DATUM);  // 还原，避免影响后续页面
    tft.unloadFont();
}

void StreamingPlayerPage::drawDisconnectedOverlay(bool visible) {
    // 不清屏，保留最后一帧画面，仅在屏幕中间叠加"连接中断..."
    // visible=false 时用黑色矩形擦除文字区域，实现闪烁
    auto& tft = _display.getTFT();
    tft.loadFont(font_small_20);
    tft.setTextDatum(MC_DATUM);
    int w = tft.textWidth("连接中断...");
    int h = tft.fontHeight();
    if (visible) {
        tft.setTextColor(TFT_YELLOW, TFT_BLACK);
        tft.drawString("连接中断...", 160, 85);
    } else {
        tft.fillRect(160 - w / 2 - 2, 85 - h / 2 - 2, w + 4, h + 4, TFT_BLACK);
    }
    tft.setTextDatum(TL_DATUM);  // 还原，避免影响后续页面
    tft.unloadFont();
}

void StreamingPlayerPage::sendBroadcast() {
    unsigned long n = millis();
    // 仅在未连接（ST_LISTENING）时发送广播
    if (_state != ST_LISTENING) return;
    
    if (n - _lastBroadcastT >= BROADCAST_INTERVAL_MS) {
        char msg[64];
        snprintf(msg, sizeof(msg), "ESP32:%s:%d", 
                 WiFi.localIP().toString().c_str(), SERVER_PORT);
        
        // 向整个网段广播（255.255.255.255）
        IPAddress broadcastIP(255, 255, 255, 255);
        _udp.beginPacket(broadcastIP, BROADCAST_PORT);
        _udp.print(msg);
        _udp.endPacket();
        
        ESP_LOGD(TAG, "Broadcast sent: %s", msg);
        _lastBroadcastT = n;
    }
}

void StreamingPlayerPage::stopBroadcast() {
    // 广播在连接成功后由 _state 变为 ST_PLAYING 自动停止
    // 也可主动停止：_udp.stop();
    ESP_LOGI(TAG, "Broadcast stopped (client connected)");
    _lastBroadcastT = 0;  // 停止后重置，方便重连后重新触发
}

// UDP 像素数据：每个数据报自带完整矩形头，无需重组；截断/非法包直接丢弃。
// 累积本批已渲染字节数，处理完一批后回一个 ACK，供主机做在途流量控制。
void StreamingPlayerPage::handleUdpData() {
    auto& tft = _display.getTFT();
    // 组帧超时丢弃：宁可丢整帧，也不显示残缺画面
    if (_fbActive && millis() - _fbStartT > 250) {
        _fbActive = false;
    }
    bool rendered = false;
    int packetSize;
    while ((packetSize = _udpData.parsePacket()) > 0) {
        if (packetSize < HEADER_SIZE || packetSize > HEADER_SIZE + UDP_CHUNK_DATA) {
            _udpData.flush();
            continue;
        }
        int len = _udpData.read(_udpBuf, sizeof(_udpBuf));
        if (len < HEADER_SIZE) {
            continue;
        }
        uint16_t x = ((uint16_t)_udpBuf[0] << 8) | _udpBuf[1];
        uint16_t y = ((uint16_t)_udpBuf[2] << 8) | _udpBuf[3];
        uint16_t w = ((uint16_t)_udpBuf[4] << 8) | _udpBuf[5];
        uint16_t h = ((uint16_t)_udpBuf[6] << 8) | _udpBuf[7];
        uint32_t dataLen = ((uint32_t)_udpBuf[8] << 24) | ((uint32_t)_udpBuf[9] << 16) |
                           ((uint32_t)_udpBuf[10] << 8) | _udpBuf[11];

        if (x == 0xFFFF && y == 0xFFFF) {          // 心跳
            _lastFrameT = millis();
            continue;
        }
        if (x == CONFIG_MAGIC && y == CONFIG_MAGIC) {  // 主机请求开启 ACK
            _ackEnabled = true;
            continue;
        }

        // 帧开始：记录尺寸与总字节数，原点由第一个数据块确定
        if (x == FRAME_BEGIN_MAGIC && y == FRAME_BEGIN_MAGIC) {
            _fbActive = false;
            if (_fb && w > 0 && h > 0 && (uint32_t)w * h * 2 == dataLen && dataLen <= FB_CAPACITY) {
                _fbW = w;
                _fbH = h;
                _fbNeed = dataLen;
                _fbGot = 0;
                _fbActive = true;
                _fbStartT = millis();
            }
            continue;
        }

        // 帧结束：只有完整收齐才一次性刷屏，否则整帧丢弃
        if (x == FRAME_END_MAGIC && y == FRAME_END_MAGIC) {
            if (_fbActive && _fbGot == _fbNeed) {
                uint32_t pr0 = micros();
                tft.setSwapBytes(true);
                tft.pushImage(_fbX, _fbY, _fbW, _fbH, _fb);
                tft.setSwapBytes(false);
                s_profRenderUs += micros() - pr0;
                s_profPackets++;
            }
            _fbActive = false;
            continue;
        }

        // 组帧中的数据块：必须严格连续，乱序/缺失即放弃本帧
        if (_fbActive) {
            uint32_t rowBytes = (uint32_t)_fbW * 2;
            if (_fbGot == 0) {
                _fbX = x;
                _fbY = y;
            }
            bool contiguous = (w == _fbW && x == _fbX && rowBytes > 0 &&
                               y == _fbY + _fbGot / rowBytes &&
                               dataLen + HEADER_SIZE == (uint32_t)len &&
                               _fbGot + dataLen <= _fbNeed);
            if (!contiguous) {
                _fbActive = false;
                continue;
            }
            memcpy((uint8_t*)_fb + _fbGot, _udpBuf + HEADER_SIZE, dataLen);
            _fbGot += dataLen;
            _lastFrameT = millis();
            continue;
        }
        if (dataLen + HEADER_SIZE != (uint32_t)len || w == 0 || h == 0 || x >= 320 || y >= 170) {
            continue;
        }
        uint32_t pr0 = micros();
        tft.setSwapBytes(true);
        tft.pushImage(x, y, w, h, (uint16_t*)(_udpBuf + HEADER_SIZE));
        tft.setSwapBytes(false);
        s_profRenderUs += micros() - pr0;
        s_profPackets++;
        _lastFrameT = millis();
        _udpAckBytes += dataLen;
        rendered = true;
        if (_udpAckBytes >= 32768 && _ackEnabled) {
            sendUdpAck();   // 防止 16 位 ACK 字节字段溢出
        }
    }
    if (rendered && _ackEnabled && _udpAckBytes > 0) {
        sendUdpAck();
    }
}

void StreamingPlayerPage::sendUdpAck() {
    uint32_t bytes = _udpAckBytes;
    _udpAckBytes = 0;
    uint8_t buf[HEADER_SIZE];
    buf[0] = (uint8_t)(ACK_MAGIC >> 8);
    buf[1] = (uint8_t)(ACK_MAGIC & 0xFF);
    buf[2] = (uint8_t)(ACK_MAGIC >> 8);
    buf[3] = (uint8_t)(ACK_MAGIC & 0xFF);
    buf[4] = (uint8_t)(bytes >> 8);
    buf[5] = (uint8_t)(bytes & 0xFF);
    buf[6] = 0;
    buf[7] = 0;
    buf[8] = 0;
    buf[9] = 0;
    buf[10] = 0;
    buf[11] = 0;
    _udpData.beginPacket(_udpData.remoteIP(), _udpData.remotePort());
    _udpData.write(buf, HEADER_SIZE);
    _udpData.endPacket();
}

// ---- 设备端 profiling：定位串流每包耗时（临时诊断用）----
static void streamProfTick() {
    uint32_t now = millis();
    uint32_t dt = now - s_profT;
    if (dt < 2000) {
        return;
    }
    s_profT = now;
    float secs = dt / 1000.0f;
    uint32_t updateMs = s_profUpdateUs / 1000;
    uint32_t otherMs = dt > updateMs ? dt - updateMs : 0;
    ESP_LOGI(TAG, "[PROF] update=%u/s data=%u/s pkt=%u/s | update=%ums read=%ums render=%ums other=%ums",
             (unsigned)(s_profCalls / secs), (unsigned)(s_profDataCalls / secs),
             (unsigned)(s_profPackets / secs), (unsigned)updateMs,
             (unsigned)(s_profReadUs / 1000), (unsigned)(s_profRenderUs / 1000),
             (unsigned)otherMs);
    s_profCalls = s_profDataCalls = s_profPackets = 0;
    s_profUpdateUs = s_profReadUs = s_profRenderUs = 0;
}

// 回传渲染确认：X/Y=0xFFFE，W=已渲染字节数，H=渲染耗时(ms)，DataLen=0。
// 注意：本核的 WiFiClient::availableForWrite() 未重写、恒为 0，不能用它判断，
// 这里用非阻塞 send，主机不读取时直接丢弃，绝不阻塞渲染循环。
void StreamingPlayerPage::sendAck(uint16_t bytesRendered, uint16_t renderMs) {
    if (!_tcpClient.connected()) {
        return;
    }
    uint8_t buf[HEADER_SIZE];
    buf[0] = (uint8_t)(ACK_MAGIC >> 8);
    buf[1] = (uint8_t)(ACK_MAGIC & 0xFF);
    buf[2] = (uint8_t)(ACK_MAGIC >> 8);
    buf[3] = (uint8_t)(ACK_MAGIC & 0xFF);
    buf[4] = (uint8_t)(bytesRendered >> 8);
    buf[5] = (uint8_t)(bytesRendered & 0xFF);
    buf[6] = (uint8_t)(renderMs >> 8);
    buf[7] = (uint8_t)(renderMs & 0xFF);
    buf[8] = 0;
    buf[9] = 0;
    buf[10] = 0;
    buf[11] = 0;
    send(_tcpClient.fd(), buf, HEADER_SIZE, MSG_DONTWAIT);
}

bool StreamingPlayerPage::listenForClient() {    if (_tcpClient.connected()) {
        return true;
    }

    WiFiClient newClient = _tcpServer.available();
    if (newClient) {
        if (_tcpClient.connected()) {
            _tcpClient.stop();
        }
        _tcpClient = newClient;
        _tcpClient.setNoDelay(true);
        _tcpClient.setTimeout(5);

        int rcvbuf = 65536;
        setsockopt(_tcpClient.fd(), SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

        ESP_LOGI(TAG, "Client connected: %s", _tcpClient.remoteIP().toString().c_str());

        _rdPhase = 0;
        _rdPos = 0;
        _lastFrameT = millis();
        _ackEnabled = false;   // 由新客户端重新发送 CONFIG 包开启
        _state = ST_PLAYING;
        _overlayVisible = false;
        // 重连时清屏，移除上一帧及"连接中断..."叠加层
        if (_hasConnectedOnce) {
            _display.getTFT().fillScreen(TFT_BLACK);
        }
        _hasConnectedOnce = true;
        // 连接后停止广播
        ESP_LOGI(TAG, "连接后调用 stopBroadcast");
        stopBroadcast();
        _connectionFailureCount = 0;
        return true;
    }
    return false;
}

void StreamingPlayerPage::update() {
    unsigned long n = millis();

    handleUdpData();
    streamProfTick();

    if (_state == ST_LISTENING) {
        sendBroadcast();
        if (listenForClient()) {
            ESP_LOGI(TAG, "Client accepted, entering PLAYING state");
            // UDP 模式下 TCP 仅承载控制/心跳，接受连接时初始化帧计时，避免误判 RX 超时
            _lastFrameT = millis();
        }
        // 断线后"连接中断..."每秒闪烁一次（500ms亮 / 500ms灭）
        if (_hasConnectedOnce && n - _lastOverlayToggleT >= 500) {
            _lastOverlayToggleT = n;
            _overlayVisible = !_overlayVisible;
            drawDisconnectedOverlay(_overlayVisible);
        }
        return;
    }

    if (_state == ST_PLAYING) {
        if (!_tcpClient.connected()) {
            ESP_LOGI(TAG, "Client disconnected");
            _tcpClient.stop();
            _state = ST_LISTENING;
            _lastClientDisconnectT = millis();
            _overlayVisible = true;
            _lastOverlayToggleT = n;
            drawDisconnectedOverlay(true);
            return;
        }

        auto& tft = _display.getTFT();
        unsigned long loopStart = n;
        uint32_t profT0 = micros();
        bool profHadData = false;

        while (_tcpClient.available() > 0) {
            profHadData = true;
            if (millis() - loopStart > 50) {
                break;
            }

            if (_rdPhase == 0) {
                size_t available = _tcpClient.available();
                size_t to_read = min(available, (size_t)(HEADER_SIZE - _rdPos));
                uint32_t r0 = micros();
                size_t bytes_read = _tcpClient.read(_rawBuf + _rdPos, to_read);
                s_profReadUs += micros() - r0;

                if (bytes_read <= 0) {
                    break;
                }

                _rdPos += bytes_read;

                if (_rdPos >= HEADER_SIZE) {
                    _frameX = ((uint16_t)_rawBuf[0] << 8) | _rawBuf[1];
                    _frameY = ((uint16_t)_rawBuf[2] << 8) | _rawBuf[3];
                    _frameW = ((uint16_t)_rawBuf[4] << 8) | _rawBuf[5];
                    _frameH = ((uint16_t)_rawBuf[6] << 8) | _rawBuf[7];
                    _dataLen = ((uint32_t)_rawBuf[8] << 24) |
                               ((uint32_t)_rawBuf[9] << 16) |
                               ((uint32_t)_rawBuf[10] << 8) |
                               _rawBuf[11];

                    // 检测心跳包 (x=0xFFFF)
                    if (_frameX == 0xFFFF && _frameY == 0xFFFF && _dataLen == 0) {
                        _lastFrameT = n;
                        _rdPhase = 0;
                        _rdPos = 0;
                        continue;
                    }

                    // 控制包：PC 请求开启 ACK 回压（旧版主机不发送，行为不变）
                    if (_frameX == CONFIG_MAGIC && _frameY == CONFIG_MAGIC && _dataLen == 0) {
                        if (!_ackEnabled) {
                            ESP_LOGI(TAG, "ACK backpressure enabled by host");
                        }
                        _ackEnabled = true;
                        _rdPhase = 0;
                        _rdPos = 0;
                        continue;
                    }

                    if (_dataLen > MAX_CHUNK_SIZE) {
                        ESP_LOGE(TAG, "Error: DataLen(%u) exceeds buffer size(%u)",
                                      _dataLen, MAX_CHUNK_SIZE);
                        _tcpClient.stop();
                        _state = ST_LISTENING;
                        _lastClientDisconnectT = millis();
                        _overlayVisible = true;
                        _lastOverlayToggleT = n;
                        drawDisconnectedOverlay(true);
                        return;
                    }

                    _rdPhase = 1;
                    _rdPos = 0;
                }
            } else if (_rdPhase == 1) {
                size_t available = _tcpClient.available();
                size_t to_read = min(available, (size_t)(_dataLen - _rdPos));
                uint32_t r0 = micros();
                size_t bytes_read = _tcpClient.read(_rawBuf + _rdPos, to_read);
                s_profReadUs += micros() - r0;

                if (bytes_read <= 0) {
                    break;
                }

                _rdPos += bytes_read;

                if (_rdPos >= _dataLen) {
                    _lastFrameT = n;
                    if (_frameW > 0 && _frameH > 0 && _frameX < 320 && _frameY < 170) {
                        unsigned long renderStart = millis();
                        uint32_t pr0 = micros();
                        tft.setSwapBytes(true);
                        tft.pushImage(_frameX, _frameY, _frameW, _frameH, (uint16_t*)_rawBuf);
                        tft.setSwapBytes(false);
                        s_profRenderUs += micros() - pr0;
                        s_profPackets++;
                        if (_ackEnabled) {
                            sendAck((uint16_t)_dataLen, (uint16_t)(millis() - renderStart));
                        }
                    }
                    _rdPhase = 0;
                    _rdPos = 0;
                }
            }
        }

        // 注意必须用当前 millis()：n 是 update() 入口值，而 UDP 分支会把
        // _lastFrameT 更新到更晚的时间，用 n 会发生无符号下溢导致误判超时
        if (millis() - _lastFrameT > 15000) {
            ESP_LOGW(TAG, "RX timeout, closing client");
            _tcpClient.stop();
            _state = ST_LISTENING;
            _lastClientDisconnectT = millis();
            _overlayVisible = true;
            _lastOverlayToggleT = n;
            drawDisconnectedOverlay(true);
        }

        s_profCalls++;
        if (profHadData) {
            s_profDataCalls++;
        }
        s_profUpdateUs += micros() - profT0;

        return;
    }
}

void StreamingPlayerPage::onTouch(PageTouchType type) {
    if (type == TOUCH_SHORT_BASE) {
        ESP_LOGI(TAG, "Touch - exiting");
        return;
    }

    if (type == TOUCH_DOUBLE_BASE && (_state == ST_ERROR || _state == ST_LISTENING)) {
        ESP_LOGI(TAG, "Double touch - retrying listen");
        _state = ST_LISTENING;
        _connectionFailureCount = 0;
        _lastClientDisconnectT = 0;
        drawConnectingScreen();
    }
}
