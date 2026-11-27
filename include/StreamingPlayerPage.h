#ifndef STREAMING_PLAYER_PAGE_H
#define STREAMING_PLAYER_PAGE_H

#include "PageBase.h"
#include "DisplayManager.h"
#include <WiFi.h>
#include <WiFiUdp.h>

class StreamingPlayerPage : public PageBase {
public:
    StreamingPlayerPage(DisplayManager& display);
    ~StreamingPlayerPage();
    
    void onEnter() override;
    void onExit() override;
    void update() override;
    void onTouch(PageTouchType type) override;

private:
    DisplayManager& _display;

    static constexpr uint16_t SERVER_PORT = 8888;
    static constexpr uint16_t BROADCAST_PORT = 8889;  // PC 监听广播的 UDP 端口
    static constexpr uint16_t UDP_DATA_PORT = 8890;   // UDP 像素数据端口
    static constexpr uint16_t BROADCAST_INTERVAL_MS = 2000;  // 广播间隔（毫秒）

    static const int HEADER_SIZE = 12;
    static const int MAX_CHUNK_SIZE = 8192;
    static const int BUFFER_SIZE = HEADER_SIZE + MAX_CHUNK_SIZE;
    // 单个 UDP 数据报像素载荷：12+1280=1292 字节，低于 1500 MTU。
    // 实测大于 MTU 的 IP 分片包在本机 lwIP 上几乎全部被丢弃，不可使用
    static const int UDP_CHUNK_DATA = 1280;

    // 控制包魔数：PC 发 0xFFFD 开启 ACK 回压；设备用 0xFFFE 回传渲染确认
    static constexpr uint16_t CONFIG_MAGIC = 0xFFFD;
    static constexpr uint16_t ACK_MAGIC = 0xFFFE;
    // UDP 原子帧控制：0xFFFC=帧开始（W/H=矩形尺寸，DataLen=总字节数），0xFFFB=帧结束（收齐才刷屏）
    static constexpr uint16_t FRAME_BEGIN_MAGIC = 0xFFFC;
    static constexpr uint16_t FRAME_END_MAGIC = 0xFFFB;
    static constexpr uint32_t FB_CAPACITY = 32768;   // 原子帧（带）缓冲容量，须与主机 udp_frame_max_bytes 一致
    
    enum State { ST_LISTENING, ST_CONNECTED, ST_PLAYING, ST_ERROR };
    State _state = ST_LISTENING;
    
    WiFiServer _tcpServer;
    WiFiClient _tcpClient;
    WiFiUDP _udp;                         // UDP 广播实例
    WiFiUDP _udpData;                     // UDP 像素数据接收
    uint8_t _udpBuf[HEADER_SIZE + UDP_CHUNK_DATA];  // UDP 专用接收缓冲，避免与 TCP 解析共用
    uint32_t _udpAckBytes = 0;            // 本批 UDP 已渲染字节数（用于累积 ACK）

    // UDP 原子帧缓冲：整帧收齐后一次性 pushImage，避免逐条刷屏造成撕裂
    uint16_t* _fb = nullptr;
    uint32_t _fbNeed = 0;                 // 本帧总字节数
    uint32_t _fbGot = 0;                  // 已接收字节数
    uint16_t _fbW = 0, _fbH = 0;          // 帧矩形尺寸
    uint16_t _fbX = 0, _fbY = 0;          // 帧矩形原点（取首个数据块坐标）
    bool _fbActive = false;               // 是否正在组帧
    unsigned long _fbStartT = 0;          // 组帧起始时间（超时丢弃）
    unsigned long _lastBroadcastT = 0;    // 上次广播时间戳
    uint8_t* _rawBuf = nullptr;
    int _rdPhase = 0;
    int _rdPos = 0;
    unsigned long _lastFrameT = 0;
    unsigned long _lastConnectAttempt = 0;
    unsigned long _lastClientDisconnectT = 0;
    int _connectionFailureCount = 0;
    const int MAX_CONNECTION_FAILURES = 999999;
    bool _hasConnectedOnce = false;  // 是否已连接过客户端（用于区分首次等待与断线重连）
    bool _ackEnabled = false;        // PC 是否请求了 ACK 回压（旧版主机不发，保持兼容）
    bool _overlayVisible = false;              // "连接中断..." 当前是否可见（闪烁用）
    unsigned long _lastOverlayToggleT = 0;     // 上次闪烁切换时间戳
    
    uint16_t _frameX = 0;
    uint16_t _frameY = 0;
    uint16_t _frameW = 0;
    uint16_t _frameH = 0;
    uint32_t _dataLen = 0;

    bool listenForClient();
    void drawConnectingScreen();
    void drawErrorScreen(const char* msg);
    void drawDisconnectedOverlay(bool visible);   // 断线时不清屏，仅叠加"连接中断..."，visible=false时擦除
    void sendBroadcast();        // 发送 UDP 广播包（仅在未连接时调用）
    void stopBroadcast();        // 停止广播（连接成功后停止）
    void sendAck(uint16_t bytesRendered, uint16_t renderMs);  // 回传渲染确认，供 PC 做回压
    void handleUdpData();          // 处理 UDP 像素数据报（每个数据报一个完整矩形）
    void sendUdpAck();             // 回传 UDP 累积确认（W=已渲染字节数）
};

#endif
