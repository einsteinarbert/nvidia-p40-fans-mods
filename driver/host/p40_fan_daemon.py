#!/usr/bin/env python3
"""
Daemon đọc nhiệt độ GPU từ nvidia-smi và gửi sang Arduino Uno qua USB-UART.
Chạy trên Ubuntu 24.04 / 26.04 (cần gói: sudo apt install -y python3-serial).
"""

from __future__ import annotations

import argparse
import glob
import logging
import signal
import subprocess
import sys
import time
from typing import Optional

try:
    import serial
    import serial.tools.list_ports
    HAS_PYSERIAL = True
except ImportError:
    serial = None  # type: ignore[assignment]
    HAS_PYSERIAL = False


LOG = logging.getLogger("p40-fan")
RUNNING = True


def handle_signal(signum: int, _frame) -> None:
    global RUNNING
    LOG.info("Nhận tín hiệu %s, chuẩn bị dừng và đưa quạt về chế độ an toàn...", signum)
    RUNNING = False


def find_arduino_port() -> Optional[str]:
    """Tự động tìm cổng Serial của Arduino Uno (/dev/ttyACM* hoặc /dev/ttyUSB*)."""
    known_vids = {0x2341, 0x2A03, 0x1A86, 0x0403, 0x10C4}
    ports = list(serial.tools.list_ports.comports())

    for port in ports:
        if port.vid in known_vids:
            return port.device

    for port in ports:
        desc = (port.description or "").lower()
        if "arduino" in desc or "ch340" in desc or "usb serial" in desc or "acm" in port.device.lower():
            return port.device

    candidates = sorted(glob.glob("/dev/ttyACM*") + glob.glob("/dev/ttyUSB*"))
    return candidates[0] if candidates else None


def resolve_gpu_index(gpu_arg: str, gpu_match: Optional[str]) -> Optional[str]:
    """Xác định index GPU cần theo dõi nếu dùng --gpu-match (ví dụ 'P40')."""
    if not gpu_match:
        return gpu_arg

    try:
        out = subprocess.check_output(
            ["nvidia-smi", "--query-gpu=index,name", "--format=csv,noheader"],
            text=True,
            timeout=3.0,
        )
    except (subprocess.SubprocessError, OSError) as exc:
        LOG.warning("Không truy vấn được danh sách GPU: %s", exc)
        return None

    needle = gpu_match.lower()
    for line in out.strip().splitlines():
        parts = [p.strip() for p in line.split(",", 1)]
        if len(parts) == 2 and needle in parts[1].lower():
            return parts[0]

    LOG.warning("Không tìm thấy GPU khớp chuỗi '%s' trong nvidia-smi", gpu_match)
    return None


def read_gpu_temp(gpu_index: str) -> Optional[float]:
    """Đọc nhiệt độ GPU (°C) từ nvidia-smi. Trả về None nếu lỗi."""
    cmd = ["nvidia-smi", "--query-gpu=temperature.gpu", "--format=csv,noheader,nounits"]
    if gpu_index.lower() != "all":
        cmd.extend(["-i", gpu_index])

    try:
        out = subprocess.check_output(cmd, text=True, timeout=3.0)
    except (subprocess.SubprocessError, OSError) as exc:
        LOG.warning("Lỗi gọi nvidia-smi: %s", exc)
        return None

    temps = []
    for line in out.strip().splitlines():
        val_str = line.strip()
        if not val_str:
            continue
        try:
            temps.append(float(val_str))
        except ValueError:
            LOG.warning("Giá trị nhiệt độ không hợp lệ từ nvidia-smi: %r", val_str)

    return max(temps) if temps else None


def drain_serial_lines(ser: serial.Serial, log_stat: bool) -> None:
    """Đọc các dòng phản hồi từ Arduino để tránh đầy buffer và ghi log cảnh báo."""
    while ser.in_waiting > 0:
        try:
            raw = ser.readline()
        except serial.SerialException:
            raise
        text = raw.decode("utf-8", errors="replace").strip()
        if not text:
            continue
        if text.startswith("WARN:") or text.startswith("ERR:"):
            LOG.warning("[Arduino] %s", text)
        elif text.startswith("INFO:") or text.startswith("BOOT:"):
            LOG.info("[Arduino] %s", text)
        elif text.startswith("STAT,") and log_stat:
            LOG.info("[Arduino] %s", text)


def run_loop(args: argparse.Namespace) -> int:
    ser: Optional[serial.Serial] = None
    last_stat_log = 0.0

    while RUNNING:
        # 1. Mở kết nối Serial nếu chưa kết nối
        if ser is None or not ser.is_open:
            port = args.port or find_arduino_port()
            if not port:
                LOG.warning("Chưa tìm thấy cổng Serial của Arduino. Thử lại sau 2s...")
                time.sleep(2.0)
                continue

            try:
                LOG.info("Đang kết nối Arduino tại %s (%d baud)...", port, args.baud)
                ser = serial.Serial(port, args.baud, timeout=0.5, write_timeout=1.0)
                # Mở cổng Serial trên Uno kích hoạt DTR reset -> chờ bootloader khởi động
                time.sleep(2.2)
                ser.reset_input_buffer()
                drain_serial_lines(ser, log_stat=True)
            except (serial.SerialException, OSError) as exc:
                LOG.error("Không mở được cổng %s: %s", port, exc)
                ser = None
                time.sleep(2.0)
                continue

        # 2. Đọc nhiệt độ GPU
        gpu_idx = resolve_gpu_index(args.gpu, args.gpu_match)
        temp = read_gpu_temp(gpu_idx) if gpu_idx is not None else None

        # 3. Gửi qua USB-UART sang Arduino
        try:
            if temp is not None:
                payload = f"T:{temp:.1f}\n".encode("ascii")
                ser.write(payload)
                ser.flush()
                LOG.debug("Sent: T:%.1f", temp)
            else:
                # Không đọc được nhiệt độ -> ép Arduino về failsafe 12V MAX ngay
                ser.write(b"FAILSAFE\n")
                ser.flush()
                LOG.warning("Không đọc được nhiệt độ GPU -> gửi FAILSAFE")

            time.sleep(0.05)
            now = time.monotonic()
            show_stat = (now - last_stat_log) >= args.stat_interval
            if show_stat:
                last_stat_log = now
            drain_serial_lines(ser, log_stat=show_stat)
        except (serial.SerialException, OSError) as exc:
            LOG.error("Mất kết nối Serial với Arduino: %s", exc)
            try:
                ser.close()
            except OSError:
                pass
            ser = None
            time.sleep(2.0)
            continue

        # Nghỉ tới chu kỳ tiếp theo
        sleep_step = 0.2
        slept = 0.0
        while RUNNING and slept < args.interval:
            time.sleep(min(sleep_step, args.interval - slept))
            slept += sleep_step

    # Khi dừng service sạch sẽ -> đưa Arduino về Failsafe 12V MAX
    if ser is not None and ser.is_open:
        try:
            ser.write(b"FAILSAFE\n")
            ser.flush()
            time.sleep(0.1)
            ser.close()
        except OSError:
            pass

    LOG.info("Đã dừng p40-fan daemon.")
    return 0


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Gửi nhiệt độ GPU từ nvidia-smi sang Arduino Uno điều khiển quạt."
    )
    parser.add_argument(
        "--port",
        default=None,
        help="Cổng Serial Arduino (ví dụ /dev/ttyACM0). Mặc định tự động tìm.",
    )
    parser.add_argument(
        "--baud",
        type=int,
        default=115200,
        help="Tốc độ baud (mặc định: 115200).",
    )
    parser.add_argument(
        "--gpu",
        default="0",
        help="Index GPU trong nvidia-smi hoặc 'all' để lấy max (mặc định: 0).",
    )
    parser.add_argument(
        "--gpu-match",
        default=None,
        help="Tự động chọn GPU có tên chứa chuỗi này (ví dụ: P40).",
    )
    parser.add_argument(
        "--interval",
        type=float,
        default=1.0,
        help="Chu kỳ gửi nhiệt độ (giây, mặc định: 1.0, phải < 5.0s watchdog).",
    )
    parser.add_argument(
        "--stat-interval",
        type=float,
        default=10.0,
        help="Chu kỳ in dòng STAT từ Arduino ra log (giây, mặc định: 10.0).",
    )
    parser.add_argument(
        "--verbose",
        action="store_true",
        help="In thêm log debug.",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    if not HAS_PYSERIAL:
        print(
            "Lỗi: Thiếu thư viện pyserial. Cài đặt trên Ubuntu bằng lệnh:\n"
            "  sudo apt update && sudo apt install -y python3-serial",
            file=sys.stderr,
        )
        return 1

    logging.basicConfig(
        level=logging.DEBUG if args.verbose else logging.INFO,
        format="%(asctime)s [%(levelname)s] %(message)s",
        datefmt="%Y-%m-%d %H:%M:%S",
    )
    signal.signal(signal.SIGINT, handle_signal)
    signal.signal(signal.SIGTERM, handle_signal)
    return run_loop(args)


if __name__ == "__main__":
    sys.exit(main())
