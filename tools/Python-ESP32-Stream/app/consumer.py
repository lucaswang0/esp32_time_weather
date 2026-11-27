"""帧消费线程：脏矩形差分、自适应阈值、ACK 回压、单帧预算发送、心跳保活。"""
from __future__ import annotations

import logging
import queue
import socket
import threading
import time
from collections import deque

from PIL import Image

from . import imaging

log = logging.getLogger(__name__)

# 状态事件最小上报间隔
_STATS_INTERVAL = 1.0


def pick_bands(bands: list, start: int, budget_bytes: int) -> tuple[int, int]:
    """从 start 起按预算挑选可发送的条带数量与总字节数。

    预算再小也至少返回 1 条，避免完全卡住。
    """
    count, total = 0, 0
    while count < len(bands):
        _x, _y, w, h = bands[(start + count) % len(bands)]
        size = w * h * 2
        if budget_bytes > 0 and count > 0 and total + size > budget_bytes:
            break
        total += size
        count += 1
    return count, total


class ConnectionHolder:
    """跨线程共享当前 TCP 连接（pipeline 写，consumer 读）。"""

    def __init__(self):
        self.sock: socket.socket | None = None


class FrameConsumer:
    """单 session 的帧消费/发送循环。"""

    def __init__(self, settings: dict, frames_queue: queue.Queue,
                 holder: ConnectionHolder, event_queue: queue.Queue,
                 global_stop: threading.Event, internal_stop: threading.Event):
        self.s = settings
        self.q = frames_queue
        self.holder = holder
        self.events = event_queue
        self.global_stop = global_stop
        self.internal_stop = internal_stop
        self._prev: Image.Image | None = None
        self._force_full = False
        self._threshold = settings.get("min_dirty_rect_threshold", 1)
        self._times: deque = deque(maxlen=settings.get("fps_history_size", 3))
        self._frames_sent = 0
        self._bytes_sent = 0
        self._last_heartbeat = 0.0
        self._last_stats = 0.0
        # 回压与单帧预算
        self._window = int(settings.get("ack_window_bytes", 0))
        self._budget = int(settings.get("max_frame_bytes", 0))
        self._ack_timeout = float(settings.get("ack_timeout_sec", 1.0))
        self._inflight = 0
        self._ack_cv = threading.Condition()
        self._band_cursor = 0
        # UDP 像素通道（TCP 仍负责连接管理与心跳）
        self._transport = str(settings.get("transport", "tcp")).lower()
        self._udp_port = int(settings.get("udp_port", 8890))
        self._udp_chunk = int(settings.get("udp_chunk_data_size", 1280))
        self._udp_sock: socket.socket | None = None
        # UDP 令牌桶限速与周期全帧重同步
        self._udp_rate = float(settings.get("udp_rate_bytes_per_sec", 900000))
        self._full_refresh_sec = float(settings.get("udp_full_refresh_sec", 3.0))
        self._tb_tokens = 32768.0
        self._tb_last = time.monotonic()
        self._last_full_refresh = time.monotonic()

    def reset_full_frame(self) -> None:
        """请求下一帧全量发送（热切换画面源后调用）。"""
        self._force_full = True
        self._band_cursor = 0

    def run(self) -> None:
        """consumer 主循环，socket 错误时退出由 pipeline 重连。"""
        log.info("消费线程启动")
        self._last_heartbeat = time.monotonic()
        try:
            self._open_link()
        except OSError as e:
            log.warning("开启 ACK 回压失败: %s", e)
            self._emit_stats(force=True, connected=False)
            return
        last_frame_t = time.monotonic()
        while not self._should_stop():
            try:
                frame = self.q.get(timeout=0.5)
            except queue.Empty:
                if not self._heartbeat_or_break():
                    break
                continue
            now = time.monotonic()
            frame_interval = now - last_frame_t
            last_frame_t = now
            try:
                self._process(frame)
                self._update_threshold(frame_interval)
            except socket.error as e:
                log.warning("发送失败: %s，等待重连", e)
                break
            except Exception:
                log.exception("消费循环异常")
                break
            finally:
                self.q.task_done()
        self._emit_stats(force=True, connected=False)
        if self._udp_sock is not None:
            try:
                self._udp_sock.close()
            except OSError:
                pass
            self._udp_sock = None
        log.info("消费线程停止")

    # ---------- 回压 ----------

    def _open_link(self) -> None:
        """建立像素通道并开启 ACK 回压：UDP 模式另起数据报 socket，TCP 仅保留控制。"""
        if self.holder.sock is None:
            return
        if self._transport == "udp":
            host = self.holder.sock.getpeername()[0]
            self._udp_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self._udp_sock.settimeout(1.0)
            self._udp_sock.connect((host, self._udp_port))
            # UDP 用令牌桶限速，不走 ACK 回压：ACK 往返延迟会把速率压到 1/5
            log.info("UDP 推流通道已建立: %s:%d (限速=%d B/s)", host, self._udp_port, int(self._udp_rate))
            return
        if self._window <= 0:
            return
        self.holder.sock.sendall(imaging.config_packet())
        threading.Thread(target=self._ack_loop, args=(self.holder.sock,),
                         daemon=True, name="AckReader").start()

    def _ack_loop(self, sock: socket.socket) -> None:
        """读取设备回传的确认包，释放对应的在途配额（TCP 流或 UDP 数据报通用）。"""
        buf = b""
        while not self._should_stop():
            try:
                data = sock.recv(256)
            except socket.timeout:
                continue
            except OSError:
                return
            if not data:
                return
            buf += data
            while len(buf) >= imaging.HEADER_SIZE:
                x, y, w, _h, dlen = imaging.parse_header(
                    buf[:imaging.HEADER_SIZE])
                buf = buf[imaging.HEADER_SIZE:]
                if x == imaging.ACK_MARKER and y == imaging.ACK_MARKER and dlen == 0:
                    with self._ack_cv:
                        self._inflight = max(0, self._inflight - w)
                        self._ack_cv.notify_all()

    def _acquire(self, nbytes: int) -> None:
        """等待设备释放足够的在途配额；窗口 <=0 时不限制。"""
        if self._window <= 0:
            return
        nbytes = min(nbytes, self._window)
        deadline = time.monotonic() + self._ack_timeout
        with self._ack_cv:
            while self._inflight + nbytes > self._window:
                remain = deadline - time.monotonic()
                if remain <= 0:
                    # 固件不支持回压时本 session 降级，避免反复卡顿
                    self._inflight = 0
                    self._window = 0
                    log.warning("等待设备 ACK 超时，本次连接关闭回压")
                    break
                self._ack_cv.wait(remain)
            self._inflight += nbytes

    def _pace(self, nbytes: int) -> None:
        """UDP 令牌桶限速：按设备可持续接收能力发送，避免溢出丢包。"""
        if self._udp_rate <= 0:
            return
        now = time.monotonic()
        self._tb_tokens = min(self._tb_tokens + (now - self._tb_last) * self._udp_rate, 32768.0)
        self._tb_last = now
        self._tb_tokens -= nbytes
        if self._tb_tokens < 0:
            delay = -self._tb_tokens / self._udp_rate
            if delay > 0.002:
                # 留 2ms 余量，补偿 Windows 睡眠粒度（约 15ms）带来的超速
                time.sleep(delay - 0.002)

    # ---------- 帧处理 ----------

    def _heartbeat_or_break(self) -> bool:
        """空队列时发心跳；正在停止或 socket 已关闭返回 False 退出循环。"""
        if self._should_stop():
            return False
        try:
            self._maybe_heartbeat()
            return True
        except socket.error as e:
            log.warning("心跳发送失败: %s，等待重连", e)
            return False

    def _should_stop(self) -> bool:
        return self.internal_stop.is_set() or self.global_stop.is_set()

    def _process(self, frame: Image.Image) -> None:
        """处理一帧：差分 → 按预算发送条带 → 只更新已发送区域的 prev。"""
        if self._transport == "udp" and self._full_refresh_sec > 0:
            now = time.monotonic()
            if now - self._last_full_refresh >= self._full_refresh_sec:
                # UDP 无重传：周期全帧重同步，修复丢包导致的画面残留
                self._force_full = True
                self._last_full_refresh = now
        prev = None if self._force_full else self._prev
        self._force_full = False
        rect = imaging.find_dirty_rect(prev, frame, self._threshold)
        if rect is None:
            self._maybe_heartbeat()
            return
        if self._transport == "udp":
            # UDP 原子帧：整帧一次性发送，设备收齐后才刷屏，避免撕裂
            self._send_frame_udp(frame, rect)
            self._prev = frame
            self._last_heartbeat = time.monotonic()
            return
        self._send_budgeted(frame, rect)
        self._last_heartbeat = time.monotonic()

    def _send_frame_udp(self, frame: Image.Image, rect) -> None:
        """按带发送原子帧：每带 FRAME_BEGIN → 连续行块 → FRAME_END，设备收齐整带才刷屏。"""
        if self._udp_sock is None:
            raise socket.error("UDP 通道未建立")
        x, y, w, h = rect
        crop = frame.crop((x, y, x + w, y + h))
        data = imaging.image_to_rgb565_bytes(
            crop, self.s.get("gamma", 1.0), self.s.get("wb_scale", (1, 1, 1)))
        row_bytes = w * 2
        max_band = int(self.s.get("udp_frame_max_bytes", 32768))
        rows_band = max(1, max_band // row_bytes)
        rows_per = max(1, self._udp_chunk // row_bytes)
        for band_row in range(0, h, rows_band):
            bh = min(rows_band, h - band_row)
            band = data[band_row * row_bytes:(band_row + bh) * row_bytes]
            self._udp_sock.send(imaging.frame_begin_packet(w, bh, len(band)))
            for r in range(0, bh, rows_per):
                hh = min(rows_per, bh - r)
                payload = band[r * row_bytes:(r + hh) * row_bytes]
                self._pace(len(payload))
                self._udp_sock.send(imaging.pack_packet(x, y + band_row + r, w, hh, payload))
                self._frames_sent += 1
                self._bytes_sent += len(payload)
            self._udp_sock.send(imaging.frame_end_packet())

    def _send_budgeted(self, frame: Image.Image, rect) -> None:
        """按单帧字节预算发送脏矩形，条带起点轮转以防上半屏饿死下半屏。"""
        max_data = int(self.s.get("max_chunk_data_size", 8192))
        bands = list(imaging.iter_chunk_rects(*rect, max_data))
        if not bands:
            return
        start = self._band_cursor % len(bands)
        count, _total = pick_bands(bands, start, self._budget)
        for i in range(count):
            band = bands[(start + i) % len(bands)]
            self._send_band(frame, band)
            self._paste_prev(frame, band)
        self._band_cursor = (start + count) % len(bands)

    def _send_band(self, frame: Image.Image, band) -> None:
        """TCP 发送一个条带：裁剪 → 颜色校正 → RGB565 → 等配额 → 发送。"""
        cx, cy, cw, ch = band
        crop = frame.crop((cx, cy, cx + cw, cy + ch))
        data = imaging.image_to_rgb565_bytes(
            crop, self.s.get("gamma", 1.0), self.s.get("wb_scale", (1, 1, 1)))
        if self.holder.sock is None:
            raise socket.error("连接已关闭")
        self._acquire(len(data))
        self.holder.sock.sendall(imaging.pack_packet(cx, cy, cw, ch, data))
        self._frames_sent += 1
        self._bytes_sent += len(data)

    def _paste_prev(self, frame: Image.Image, band) -> None:
        """只把已发送条带写入 prev，未发送区域保持"脏"供下一帧补发。"""
        if self._prev is None or self._prev.size != frame.size:
            self._prev = Image.new("RGB", frame.size)
        x, y, w, h = band
        self._prev.paste(frame.crop((x, y, x + w, y + h)), (x, y))

    def _maybe_heartbeat(self) -> None:
        """画面静止或队列空闲时周期发心跳，保持 NAT/固件侧连接。"""
        interval = self.s.get("heartbeat_interval_sec", 2.0)
        now = time.monotonic()
        if self.holder.sock is None or now - self._last_heartbeat < interval:
            return
        try:
            self.holder.sock.sendall(imaging.heartbeat_packet())
            self._last_heartbeat = now
        except socket.error:
            raise

    def _update_threshold(self, frame_interval: float) -> None:
        """按真实帧间隔（含等待）估算 FPS，自适应调整脏矩形阈值。"""
        self._times.append(frame_interval)
        if len(self._times) < self._times.maxlen:
            return
        avg = sum(self._times) / len(self._times)
        fps = 1.0 / avg if avg > 0 else 0.0
        target = self.s.get("target_fps", 24.0)
        hyst = target * self.s.get("fps_hysteresis_factor", 0.03)
        if fps < target - hyst:
            self._threshold = min(
                self.s.get("max_dirty_rect_threshold", 180),
                self._threshold + self.s.get("threshold_adjustment_step_up", 15))
        elif fps > target + hyst:
            self._threshold = max(
                self.s.get("min_dirty_rect_threshold", 1),
                self._threshold - self.s.get("threshold_adjustment_step_down", 5))
        self._emit_stats(fps=fps)

    def _emit_stats(self, fps: float = 0.0, force: bool = False,
                    connected: bool = True) -> None:
        """节流上报 FPS/帧计数给 GUI。"""
        now = time.monotonic()
        if not force and now - self._last_stats < _STATS_INTERVAL:
            return
        self._last_stats = now
        try:
            self.events.put_nowait(
                {"kind": "stats", "connected": connected,
                 "fps": round(fps, 1), "frames": self._frames_sent})
        except queue.Full:
            pass
