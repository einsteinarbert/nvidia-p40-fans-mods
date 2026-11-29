#!/usr/bin/env python3
"""
Công cụ dòng lệnh theo dõi GPU + quạt ngoài P40 (phong cách giống nvidia-smi).
Đọc thông số GPU từ nvidia-smi và RPM/trạng thái quạt từ p40_fan_daemon.py.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
import time
from datetime import datetime
from typing import Any, Dict, List, Optional

DEFAULT_STATUS_FILE = "/tmp/p40-fan-status.json"


def query_nvidia_gpus() -> Dict[str, Any]:
    """Lấy thông tin GPU từ nvidia-smi."""
    result: Dict[str, Any] = {"driver": "N/A", "cuda": "N/A", "gpus": [], "error": None}
    try:
        out = subprocess.check_output(
            [
                "nvidia-smi",
                "--query-gpu=index,name,temperature.gpu,power.draw,power.limit,memory.used,memory.total,utilization.gpu,driver_version",
                "--format=csv,noheader,nounits",
            ],
            text=True,
            timeout=3.0,
        )
    except FileNotFoundError:
        result["error"] = "nvidia-smi not found"
        return result
    except (subprocess.SubprocessError, OSError) as exc:
        result["error"] = str(exc)
        return result

    for line in out.strip().splitlines():
        parts = [p.strip() for p in line.split(",")]
        if len(parts) < 9:
            continue
        result["driver"] = parts[8]
        result["gpus"].append(
            {
                "index": parts[0],
                "name": parts[1],
                "temp": parts[2],
                "pwr_draw": parts[3],
                "pwr_limit": parts[4],
                "mem_used": parts[5],
                "mem_total": parts[6],
                "util": parts[7],
            }
        )
    return result


def read_fan_status(path: str) -> Dict[str, Any]:
    """Đọc trạng thái quạt từ file JSON do p40_fan_daemon.py ghi."""
    if not os.path.exists(path):
        return {"available": False, "reason": "Daemon chưa chạy (không thấy file trạng thái)"}

    try:
        with open(path, "r", encoding="utf-8") as fh:
            data = json.load(fh)
    except (OSError, json.JSONDecodeError) as exc:
        return {"available": False, "reason": f"Lỗi đọc trạng thái: {exc}"}

    updated_at = float(data.get("updated_at") or 0.0)
    age = max(0.0, time.time() - updated_at) if updated_at else 9999.0
    data["available"] = True
    data["age_sec"] = round(age, 1)
    data["stale"] = age > 10.0
    return data


def fmt_fan_health(fan: Dict[str, Any]) -> str:
    if not fan.get("available"):
        return "DAEMON_OFF"
    if fan.get("stale"):
        return f"STALE ({fan['age_sec']}s)"
    if not fan.get("connected"):
        return "DISCONNECTED"
    if fan.get("stall"):
        return "STALL / JAMMED!"
    return "OK"


def box_row(content: str, width: int = 79) -> str:
    inner = width - 4
    if len(content) > inner:
        content = content[:inner]
    return f"| {content:<{inner}} |"


def render_table(gpu_info: Dict[str, Any], fan: Dict[str, Any]) -> str:
    now_str = datetime.now().strftime("%a %b %d %H:%M:%S %Y")
    lines: List[str] = []
    width = 79
    sep = "+" + "-" * (width - 2) + "+"
    eq_sep = "|" + "=" * (width - 2) + "|"

    lines.append(now_str)
    lines.append(sep)
    lines.append(box_row(f"P40-SMI 1.0    Driver Version: {gpu_info['driver']:<12}  Fan Daemon: {fmt_fan_health(fan)}", width))
    lines.append(eq_sep)

    # Phần thông số quạt ngoài Arduino + X9C103S + Tach
    if fan.get("available"):
        rpm_val = fan.get("rpm")
        rpm_str = "DISABLED" if rpm_val == -1 else (f"{rpm_val} RPM" if rpm_val is not None else "N/A")
        pct_val = fan.get("pct")
        pct_str = f"{pct_val:.0f}%" if isinstance(pct_val, (int, float)) else "N/A"
        tap_val = fan.get("tap")
        tap_str = f"{tap_val}/99" if tap_val is not None else "N/A"
        relay_str = "CTRL(NO)" if fan.get("relay") == 1 else ("12V_MAX(NC)" if fan.get("relay") == 0 else "N/A")
        mode_str = str(fan.get("mode") or "N/A")
        port_str = str(fan.get("port") or "-")
        ema_val = fan.get("ema")
        ema_str = f"{ema_val:.1f}C" if isinstance(ema_val, (int, float)) else "N/A"
        health = fmt_fan_health(fan)

        lines.append(box_row(f"Ext Fan | Speed: {rpm_str:<10} | Duty: {pct_str:<5} | Tap: {tap_str:<6} | Mode: {mode_str}", width))
        lines.append(box_row(f"Port: {port_str:<13} | Relay: {relay_str:<11} | EMA: {ema_str:<6} | Health: {health}", width))
    else:
        reason = str(fan.get("reason") or "N/A")
        lines.append(box_row(f"Ext Fan | {reason}", width))

    lines.append(sep)
    lines.append(box_row("GPU  Name                       Temp   Pwr:Usage/Cap    Memory-Usage   Util", width))
    lines.append(eq_sep)

    if gpu_info["gpus"]:
        for g in gpu_info["gpus"]:
            fan_pct = f"{fan['pct']:.0f}%" if fan.get("available") and isinstance(fan.get("pct"), (int, float)) else "--"
            target_marker = "*" if str(fan.get("gpu_index")) == str(g["index"]) else " "
            name = g["name"][:24]
            temp = f"{g['temp']}C"
            pwr = f"{g['pwr_draw']}W/{g['pwr_limit']}W"
            mem = f"{g['mem_used']}/{g['mem_total']}MiB"
            util = f"{g['util']}%"
            lines.append(box_row(f"{target_marker}{g['index']:<2}  {name:<24} {temp:>5}  {pwr:>14}  {mem:>13}  {util:>4}", width))
            if target_marker == "*":
                rpm_val = fan.get("rpm")
                rpm_txt = f"{rpm_val} RPM" if isinstance(rpm_val, int) and rpm_val >= 0 else "N/A"
                lines.append(box_row(f"     └─ Cooling (Arduino): Fan {fan_pct:>4} ({rpm_txt})  Status: {fmt_fan_health(fan)}", width))
    else:
        err = gpu_info.get("error") or "No NVIDIA GPUs detected"
        lines.append(box_row(err, width))

    lines.append(sep)
    return "\n".join(lines)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Hiển thị trạng thái NVIDIA GPU kèm tốc độ RPM quạt ngoài P40."
    )
    parser.add_argument(
        "-l",
        "--loop",
        type=float,
        default=None,
        metavar="SEC",
        help="Tự động cập nhật mỗi SEC giây (giống nvidia-smi -l 1).",
    )
    parser.add_argument(
        "--clear",
        action="store_true",
        help="Xóa màn hình mỗi lần cập nhật khi dùng --loop.",
    )
    parser.add_argument(
        "--status-file",
        default=DEFAULT_STATUS_FILE,
        help=f"Đường dẫn file JSON trạng thái quạt (mặc định: {DEFAULT_STATUS_FILE}).",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Xuất dữ liệu dạng JSON.",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        while True:
            gpu_info = query_nvidia_gpus()
            fan = read_fan_status(args.status_file)

            if args.json:
                print(json.dumps({"gpu": gpu_info, "fan": fan}, ensure_ascii=False, indent=2))
            else:
                if args.loop is not None and args.clear:
                    sys.stdout.write("\033[2J\033[H")
                print(render_table(gpu_info, fan))
                sys.stdout.flush()

            if args.loop is None or args.loop <= 0:
                break
            time.sleep(args.loop)
    except KeyboardInterrupt:
        return 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
