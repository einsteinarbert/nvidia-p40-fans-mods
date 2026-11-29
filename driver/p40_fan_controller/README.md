# P40 Fan Controller — Hướng dẫn cài đặt & hiệu chỉnh

## 1. Cấu trúc thư mục
- [HARDWARE-WIRING.md](../HARDWARE-WIRING.md): Sơ đồ đấu dây, cầu chì 12V và mạch Relay failsafe 12V MAX.
- [p40_fan_controller.ino](./p40_fan_controller.ino): Firmware Arduino Uno (lọc EMA + Fan Curve + PID + Slew-rate + Watchdog).
- [p40_fan_daemon.py](../host/p40_fan_daemon.py): Script Ubuntu đọc `nvidia-smi` và gửi nhiệt độ qua USB-UART.
- [p40-fan.service](../host/p40-fan.service): Systemd service tự chạy khi khởi động Ubuntu.

---

## 2. Nạp firmware & hiệu chỉnh X9C103S (trước khi gắn lên GPU)

1. Mở [p40_fan_controller.ino](./p40_fan_controller.ino) bằng Arduino IDE và nạp lên **Arduino Uno** (không cần cài thêm thư viện ngoài).
2. Mở **Serial Monitor** ở tốc độ **`115200` baud**, chọn line ending **`Newline`**.
3. Kiểm tra chiều biến trở bằng lệnh:
   - Gửi `RAW:0` → quan sát tốc độ quạt.
   - Gửi `RAW:99` → quan sát tốc độ quạt.
   - Mặc định code giả định cảm biến 10k NTC: `RAW:0` là **MAX (100%)**, `RAW:99` là **MIN**. Nếu máy bạn bị ngược (`RAW:99` mới là MAX), sửa 2 dòng đầu trong `p40_fan_controller.ino` và nạp lại:
     ```cpp
     const int TAP_AT_MAX_SPEED = 99;
     const int TAP_AT_MIN_SPEED = 0;
     ```
4. Thử chế độ an toàn:
   - Gửi `T:55` → Relay đóng (`relay=1`), quạt giảm tốc mượt theo đường cong.
   - Chờ quá `5 giây` không gửi thêm `T:...` → Arduino tự báo `WARN:FAILSAFE:WATCHDOG_TIMEOUT`, Relay nhả về `NC` (`relay=0`), quạt tăng lên **12V MAX**.

---

## 3. Chạy dịch vụ đọc `nvidia-smi` trên Ubuntu 24.04 / 26.04

Cài thư viện Serial hệ thống:
```bash
sudo apt update && sudo apt install -y python3-serial
```

Chạy thử trực tiếp trên Terminal (xem log live):
```bash
python3 /home/hieutt/Documents/free-cad/nvidia-p40/driver/host/p40_fan_daemon.py --gpu-match P40 --verbose
```
*(Nếu không dùng `--gpu-match P40`, bạn có thể truyền `--gpu 0` hoặc `--gpu all`.)*

### Cài chạy ngầm tự động khi bật máy (`systemd`)
```bash
sudo cp /home/hieutt/Documents/free-cad/nvidia-p40/driver/host/p40-fan.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now p40-fan.service
```

Xem trạng thái & log hoạt động:
```bash
systemctl status p40-fan.service
journalctl -u p40-fan.service -f
```
