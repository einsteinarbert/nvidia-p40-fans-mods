#!/usr/bin/env python3
"""
Daemon đọc nhiệt độ GPU từ nvidia-smi và gửi sang Arduino Uno qua USB-UART.
- Xuất trạng thái thời gian thực (bao gồm RPM từ chân Tach) ra JSON để p40-smi đọc.
- Hiện hộp thoại cảnh báo trên Ubuntu Desktop khi phát hiện quạt kẹt/cháy (stall).

Chạy trên Ubuntu 24.04 / 26.04 (cần gói: sudo apt install -y python3-serial).
"""

from __future__ import annotations

import argparse
import glob
import json
import logging
import os
import shutil
import signal
import subprocess
import sys
import time
from typing import Any, Dict, List, Optional

try:
    import serial
    import serial.tools.list_ports
    HAS_PYSERIAL = True
except ImportError:
    serial = None  # type: ignore[assignment]
    HAS_PYSERIAL = False


LOG = logging.getLogger("p40-fan")
RUNNING = True
DEFAULT_STATUS_FILE = "/tmp/p40-fan-status.json"
# Đặt giống const char DEVICE_ID[] trong p40_fan_controller.ino (hoặc truyền --device-id)
DEFAULT_DEVICE_ID = "b134e06d429a0467445417a24308ce85b77ae350c4d461fa921e84d7dad7be60"


def handle_signal(signum: int, _frame: Any) -> None:
    global RUNNING
    LOG.info("Nhận tín hiệu %s, chuẩn bị dừng và đưa quạt về chế độ an toàn...", signum)
    RUNNING = False


def list_candidate_ports() -> List[str]:
    """Liệt kê tất cả cổng USB-UART tiềm năng theo thứ tự ưu tiên."""
    known_vids = {0x2341, 0x2A03, 0x1A86, 0x0403, 0x10C4}
    ports = list(serial.tools.list_ports.comports())

    prioritized: List[str] = []
    others: List[str] = []
    for port in ports:
        dev = port.device
        if not dev or dev.startswith("/dev/ttyS"):
            continue
        desc = (port.description or "").lower()
        is_arduino_like = (
            port.vid in known_vids
            or "arduino" in desc
            or "ch340" in desc
            or "usb serial" in desc
            or "acm" in dev.lower()
        )
        if is_arduino_like:
            prioritized.append(dev)
        elif "usb" in dev.lower() or "acm" in dev.lower():
            others.append(dev)

    seen = set()
    ordered: List[str] = []
    for dev in prioritized + others + sorted(glob.glob("/dev/ttyACM*") + glob.glob("/dev/ttyUSB*")):
        if dev not in seen:
            seen.add(dev)
            ordered.append(dev)
    return ordered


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


def write_status_json(path: str, payload: Dict[str, Any]) -> None:
    """Ghi trạng thái ra JSON theo kiểu atomic để p40-smi đọc không bị lỗi cắt nửa chừng."""
    parent = os.path.dirname(os.path.abspath(path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    tmp_path = f"{path}.tmp.{os.getpid()}"
    try:
        with open(tmp_path, "w", encoding="utf-8") as fh:
            json.dump(payload, fh, ensure_ascii=False)
        os.chmod(tmp_path, 0o644)
        os.replace(tmp_path, path)
    except OSError as exc:
        LOG.debug("Không ghi được status file %s: %s", path, exc)
        try:
            if os.path.exists(tmp_path):
                os.unlink(tmp_path)
        except OSError:
            pass


def parse_stat_line(text: str) -> Optional[Dict[str, Any]]:
    """Phân tích chuỗi STAT,mode=AUTO,temp=54.2,...,rpm=2400,stall=0 từ Arduino."""
    if not text.startswith("STAT,"):
        return None
    result: Dict[str, Any] = {}
    for token in text[5:].split(","):
        if "=" not in token:
            continue
        key, val = token.split("=", 1)
        if key in ("temp", "ema", "pct"):
            try:
                result[key] = float(val)
            except ValueError:
                pass
        elif key in ("tap", "relay", "rpm"):
            try:
                result[key] = int(val)
            except ValueError:
                pass
        elif key == "stall":
            result[key] = (val == "1")
        else:
            result[key] = val
    return result


def build_desktop_env() -> Dict[str, str]:
    """Chuẩn bị biến môi trường DISPLAY/DBUS để popup GUI chạy được cả từ systemd."""
    env = os.environ.copy()
    uid = os.getuid()
    runtime_dir = env.get("XDG_RUNTIME_DIR") or f"/run/user/{uid}"
    if os.path.isdir(runtime_dir):
        env.setdefault("XDG_RUNTIME_DIR", runtime_dir)
        bus_path = os.path.join(runtime_dir, "bus")
        if os.path.exists(bus_path):
            env.setdefault("DBUS_SESSION_BUS_ADDRESS", f"unix:path={bus_path}")

    if "DISPLAY" not in env:
        x_sockets = sorted(glob.glob("/tmp/.X11-unix/X*"))
        if x_sockets:
            disp_num = os.path.basename(x_sockets[0]).lstrip("X")
            env["DISPLAY"] = f":{disp_num}"
        else:
            env["DISPLAY"] = ":0"
    return env


class AlertManager:
    """Hiển thị thông báo + hộp thoại cảnh báo trên Ubuntu Desktop có giới hạn tần suất."""

    def __init__(self, enabled: bool, cooldown_sec: float) -> None:
        self.enabled = enabled
        self.cooldown_sec = cooldown_sec
        self.last_alert_ts = 0.0
        self.active_dialog: Optional[subprocess.Popen] = None

    def notify_fan_stall(self, rpm: Optional[int], gpu_temp: Optional[float]) -> None:
        if not self.enabled:
            return
        now = time.monotonic()
        if now - self.last_alert_ts < self.cooldown_sec:
            return
        # Không mở thêm hộp thoại nếu hộp thoại trước đó chưa được đóng
        if self.active_dialog is not None and self.active_dialog.poll() is None:
            return

        self.last_alert_ts = now
        env = build_desktop_env()
        temp_txt = f"{gpu_temp:.0f}°C" if gpu_temp is not None else "N/A"
        rpm_txt = str(rpm) if rpm is not None else "0"
        title = "CẢNH BÁO QUẠT TESLA P40"
        body = (
            f"Phát hiện quạt tản nhiệt P40 bị KẸT hoặc CHÁY (RPM = {rpm_txt})!\n"
            f"Nhiệt độ GPU hiện tại: {temp_txt}.\n\n"
            "Arduino đã chuyển Relay sang chế độ Failsafe 12V MAX.\n"
            "Vui lòng kiểm tra ngay quạt, nguồn 12V và dây Tach!"
        )

        notify_bin = shutil.which("notify-send")
        if notify_bin:
            try:
                subprocess.Popen(
                    [notify_bin, "-u", "critical", "-i", "dialog-warning", title, body],
                    env=env,
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                )
            except OSError:
                pass

        for cmd_builder in (
            lambda b: [b, "--error", f"--title={title}", f"--text={body}", "--no-wrap"],
            lambda b: [b, "--error", body, "--title", title],
            lambda b: [b, "-center", f"{title}\n\n{body}"],
        ):
            for name, idx in (("zenity", 0), ("kdialog", 1), ("xmessage", 2)):
                binary = shutil.which(name)
                if binary and (
                    (name == "zenity" and idx == 0)
                    or (name == "kdialog" and idx == 1)
                    or (name == "xmessage" and idx == 2)
                ):
                    try:
                        self.active_dialog = subprocess.Popen(
                            cmd_builder(binary),
                            env=env,
                            stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL,
                        )
                        return
                    except OSError:
                        pass


def drain_serial_lines(
    ser: serial.Serial,
    log_stat: bool,
    state: Dict[str, Any],
    alerts: AlertManager,
) -> bool:
    """Đọc các dòng phản hồi từ Arduino, trả về True nếu nhận được phản hồi hợp lệ."""
    received_valid = False
    while ser.in_waiting > 0:
        try:
            raw = ser.readline()
        except serial.SerialException:
            raise
        text = raw.decode("utf-8", errors="replace").strip()
        if not text:
            continue

        if text == "OK" or text.startswith("OK:"):
            received_valid = True
        elif text.startswith("STAT,"):
            received_valid = True
            parsed = parse_stat_line(text)
            if parsed:
                state.update(parsed)
                if parsed.get("stall"):
                    alerts.notify_fan_stall(parsed.get("rpm"), state.get("gpu_temp"))
            if log_stat:
                LOG.info("[Arduino] %s", text)
        elif text.startswith("WARN:") or text.startswith("ERR:"):
            received_valid = True
            LOG.warning("[Arduino] %s", text)
            if "FAN_STALL" in text:
                state["stall"] = True
                alerts.notify_fan_stall(state.get("rpm"), state.get("gpu_temp"))
        elif text.startswith("INFO:") or text.startswith("BOOT:") or text.startswith("ID:"):
            received_valid = True
            LOG.info("[Arduino] %s", text)
            if "FAN_RECOVERED" in text:
                state["stall"] = False
    return received_valid


def verify_handshake(
    ser: serial.Serial,
    device_id: str,
    state: Dict[str, Any],
    alerts: AlertManager,
) -> bool:
    """Bắt tay xác thực thiết bị trả về đúng ID:<device_id>."""
    # Chờ Arduino Uno khởi động xong qua DTR reset (tối đa 2.4s), thoát sớm ngay khi thấy BOOT/STAT
    boot_deadline = time.monotonic() + 2.4
    boot_seen = False
    while RUNNING and time.monotonic() < boot_deadline and not boot_seen:
        while ser.in_waiting > 0:
            text = ser.readline().decode("utf-8", errors="replace").strip()
            if not text:
                continue
            if text.startswith("BOOT:") or text.startswith("STAT,mode="):
                if text.startswith("STAT,"):
                    parsed = parse_stat_line(text)
                    if parsed:
                        state.update(parsed)
                boot_seen = True
                break
        if not boot_seen:
            time.sleep(0.1)

    expected_reply = f"ID:{device_id}"
    for _ in range(3):
        if not RUNNING:
            return False
        ser.write(b"ID\n")
        ser.flush()
        wait_until = time.monotonic() + 0.6
        while RUNNING and time.monotonic() < wait_until:
            if ser.in_waiting > 0:
                text = ser.readline().decode("utf-8", errors="replace").strip()
                if text == expected_reply:
                    LOG.info("[Handshake] Xác thực đúng DEVICE_ID thành công.")
                    return True
                if text.startswith("ID:"):
                    LOG.warning("[Handshake] Sai DEVICE_ID (nhận %r, cần %r).", text, expected_reply)
                    return False
                if text.startswith("STAT,"):
                    parsed = parse_stat_line(text)
                    if parsed:
                        state.update(parsed)
            time.sleep(0.05)

    drain_serial_lines(ser, log_stat=False, state=state, alerts=alerts)
    return False


def open_and_verify_port(
    port: str,
    args: argparse.Namespace,
    state: Dict[str, Any],
    alerts: AlertManager,
) -> Optional[serial.Serial]:
    """Mở cổng độc quyền (exclusive) và chạy bắt tay xác thực mạch."""
    LOG.info("Đang thử kết nối %s (%d baud)...", port, args.baud)
    try:
        try:
            ser = serial.Serial(port, args.baud, timeout=0.4, write_timeout=1.0, exclusive=True)
        except TypeError:
            ser = serial.Serial(port, args.baud, timeout=0.4, write_timeout=1.0)
    except (serial.SerialException, OSError) as exc:
        msg = str(exc)
        if "lock" in msg.lower() or "busy" in msg.lower() or "resource" in msg.lower():
            LOG.warning("Cổng %s đang bị tiến trình khác chiếm giữ (Serial Monitor?): %s", port, exc)
        else:
            LOG.warning("Không mở được cổng %s: %s", port, exc)
        return None

    try:
        if args.no_handshake:
            time.sleep(2.2)
            ser.reset_input_buffer()
            return ser

        if verify_handshake(ser, args.device_id, state, alerts):
            return ser

        LOG.warning("Cổng %s không phản hồi chữ ký P40 Fan Controller (có thể là thiết bị USB khác) -> bỏ qua.", port)
    except (serial.SerialException, OSError) as exc:
        LOG.warning("Lỗi giao tiếp khi bắt tay cổng %s: %s", port, exc)

    try:
        ser.close()
    except OSError:
        pass
    return None


def run_loop(args: argparse.Namespace) -> int:
    ser: Optional[serial.Serial] = None
    last_stat_log = 0.0
    alerts = AlertManager(enabled=not args.no_gui_alert, cooldown_sec=args.alert_cooldown)
    state: Dict[str, Any] = {
        "updated_at": time.time(),
        "connected": False,
        "port": None,
        "gpu_index": args.gpu,
        "gpu_temp": None,
        "mode": "DISCONNECTED",
        "ema": None,
        "pct": None,
        "tap": None,
        "relay": None,
        "rpm": None,
        "stall": False,
    }

    sweep_temps = [30.0, 35.0, 40.0, 45.0, 50.0, 60.0, 70.0, 75.0, 80.0, 70.0, 50.0, 35.0]
    sweep_start: Optional[float] = None
    last_sweep_idx = -1

    last_rx_ts = 0.0

    while RUNNING:
        # 1. Mở kết nối Serial (khóa độc quyền + bắt tay xác thực đúng mạch P40)
        if ser is None or not ser.is_open:
            candidates = [args.port] if args.port else list_candidate_ports()
            if not candidates:
                state["connected"] = False
                state["mode"] = "DISCONNECTED"
                state["updated_at"] = time.time()
                write_status_json(args.status_file, state)
                LOG.warning("Chưa tìm thấy cổng Serial USB nào. Thử lại sau 2s...")
                time.sleep(2.0)
                continue

            for port in candidates:
                if not RUNNING:
                    break
                ser = open_and_verify_port(port, args, state, alerts)
                if ser is not None:
                    state["connected"] = True
                    state["port"] = port
                    last_rx_ts = time.monotonic()
                    drain_serial_lines(ser, log_stat=True, state=state, alerts=alerts)
                    break

            if ser is None:
                state["connected"] = False
                state["port"] = None
                state["mode"] = "DISCONNECTED"
                state["updated_at"] = time.time()
                write_status_json(args.status_file, state)
                time.sleep(2.0)
                continue

        # 2. Đọc nhiệt độ GPU (hoặc dùng nhiệt độ giả lập để test)
        if args.test_sweep:
            if sweep_start is None:
                sweep_start = time.monotonic()
            step_idx = int((time.monotonic() - sweep_start) // args.sweep_step_sec) % len(sweep_temps)
            gpu_idx = "SIM"
            temp = sweep_temps[step_idx]
            if step_idx != last_sweep_idx:
                last_sweep_idx = step_idx
                LOG.info("[TEST] Chuyển mốc giả lập %d/%d -> GPU = %.1f°C", step_idx + 1, len(sweep_temps), temp)
        elif args.sim_temp is not None:
            gpu_idx = "SIM"
            temp = args.sim_temp
        else:
            gpu_idx = resolve_gpu_index(args.gpu, args.gpu_match)
            temp = read_gpu_temp(gpu_idx) if gpu_idx is not None else None
        state["gpu_index"] = gpu_idx or args.gpu
        state["gpu_temp"] = temp

        # 3. Gửi qua USB-UART sang Arduino
        try:
            if temp is not None:
                payload = f"T:{temp:.1f}\n".encode("ascii")
                ser.write(payload)
                ser.flush()
                LOG.debug("Sent: T:%.1f", temp)
            else:
                ser.write(b"FAILSAFE\n")
                ser.flush()
                LOG.warning("Không đọc được nhiệt độ GPU -> gửi FAILSAFE")

            time.sleep(0.05)
            now = time.monotonic()
            show_stat = (now - last_stat_log) >= args.stat_interval
            if show_stat:
                last_stat_log = now
            if drain_serial_lines(ser, log_stat=show_stat, state=state, alerts=alerts):
                last_rx_ts = now

            if not args.no_handshake and (now - last_rx_ts) > args.rx_timeout:
                raise serial.SerialException(
                    f"Quá {args.rx_timeout:.1f}s không nhận được phản hồi từ Arduino"
                )

            state["connected"] = True
            state["updated_at"] = time.time()
            write_status_json(args.status_file, state)
        except (serial.SerialException, OSError) as exc:
            LOG.error("Mất kết nối Serial với Arduino: %s", exc)
            try:
                ser.close()
            except OSError:
                pass
            ser = None
            state["connected"] = False
            state["mode"] = "DISCONNECTED"
            state["updated_at"] = time.time()
            write_status_json(args.status_file, state)
            time.sleep(2.0)
            continue

        sleep_step = 0.2
        slept = 0.0
        while RUNNING and slept < args.interval:
            time.sleep(min(sleep_step, args.interval - slept))
            slept += sleep_step

    if ser is not None and ser.is_open:
        try:
            ser.write(b"FAILSAFE\n")
            ser.flush()
            time.sleep(0.1)
            ser.close()
        except OSError:
            pass

    state["connected"] = False
    state["mode"] = "STOPPED"
    state["updated_at"] = time.time()
    write_status_json(args.status_file, state)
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
        "--status-file",
        default=DEFAULT_STATUS_FILE,
        help=f"Đường dẫn ghi file trạng thái JSON (mặc định: {DEFAULT_STATUS_FILE}).",
    )
    parser.add_argument(
        "--alert-cooldown",
        type=float,
        default=60.0,
        help="Thời gian giãn cách giữa các hộp thoại cảnh báo kẹt quạt (giây, mặc định: 60).",
    )
    parser.add_argument(
        "--no-gui-alert",
        action="store_true",
        help="Tắt popup GUI cảnh báo (dùng cho server không có màn hình).",
    )
    parser.add_argument(
        "--rx-timeout",
        type=float,
        default=6.0,
        help="Timeout (giây) nếu Arduino không phản hồi -> tự đóng cổng bắt tay lại (mặc định: 6.0).",
    )
    parser.add_argument(
        "--no-handshake",
        action="store_true",
        help="Bỏ qua bước bắt tay xác thực ID mạch (chỉ dùng để debug).",
    )
    parser.add_argument(
        "--device-id",
        default=DEFAULT_DEVICE_ID,
        help=f"Mã/password xác thực khớp DEVICE_ID[] trên Arduino (mặc định: {DEFAULT_DEVICE_ID}).",
    )
    parser.add_argument(
        "--sim-temp",
        type=float,
        default=None,
        help="Giả lập nhiệt độ GPU cố định (độ C) để test không cần tải thật.",
    )
    parser.add_argument(
        "--test-sweep",
        action="store_true",
        help="Quét tự động qua toàn bộ 9 mốc 30..80C (và 88C failsafe) để test LED/quạt.",
    )
    parser.add_argument(
        "--sweep-step-sec",
        type=float,
        default=6.0,
        help="Thời gian giữ mỗi mốc khi chạy --test-sweep (giây, mặc định: 6.0).",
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
