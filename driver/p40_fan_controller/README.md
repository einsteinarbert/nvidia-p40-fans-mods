# P40 Fan Controller — Hướng dẫn cài đặt & hiệu chỉnh

## 1. Cấu trúc thư mục
- [HARDWARE-WIRING.md](../HARDWARE-WIRING.md): Sơ đồ đấu dây, cầu chì 12V, Relay failsafe và lưu ý chân **Tach**.
- [p40_fan_controller.ino](./p40_fan_controller.ino): Firmware Arduino Uno (EMA + Fan Curve + PID + Slew-rate + đọc RPM chân Tach + Watchdog).
- [p40_fan_daemon.py](../host/p40_fan_daemon.py): Daemon Ubuntu đọc `nvidia-smi`, gửi nhiệt độ sang Arduino, xuất JSON trạng thái và bật hộp thoại cảnh báo khi kẹt/cháy quạt.
- [p40_smi.py](../host/p40_smi.py): Lệnh CLI theo dõi GPU + RPM quạt giống `nvidia-smi`.
- [p40-fan.service](../host/p40-fan.service): Systemd service tự chạy khi khởi động Ubuntu.

---

## 2. Nạp firmware & hiệu chỉnh X9C103S (trước khi gắn lên GPU)

1. Mở [p40_fan_controller.ino](./p40_fan_controller.ino) bằng Arduino IDE và nạp lên **Arduino Uno** (không cần cài thêm thư viện ngoài).
   - Nếu bạn **chưa đấu dây Tach vào `D2`**, sửa `const bool TACH_ENABLED = false;` trước khi nạp để tránh báo kẹt quạt giả.
2. Mở **Serial Monitor** ở tốc độ **`115200` baud**, chọn line ending **`Newline`**.
3. Kiểm tra chiều biến trở bằng lệnh:
   - Gửi `RAW:0` và `RAW:99` để xem chiều tăng/giảm tốc độ quạt.
   - Mặc định code giả định cảm biến 10k NTC: `RAW:0` là **MAX (100%)**, `RAW:99` là **MIN**. Nếu ngược, đảo giá trị `TAP_AT_MAX_SPEED = 99` và `TAP_AT_MIN_SPEED = 0`.
4. Kiểm tra Tachometer & Failsafe:
   - Gửi `STATUS` → kiểm tra trường `rpm=...` có hiện số vòng/phút đúng không.
   - Gửi `T:55` → Relay đóng (`relay=1`), quạt chạy theo đường cong.
   - Chờ quá `5 giây` không gửi thêm `T:...` → Arduino tự báo `WARN:FAILSAFE:WATCHDOG_TIMEOUT`, Relay nhả về `NC` (`relay=0`), quạt tăng lên **12V MAX**.

---

## 3. Chạy dịch vụ trên Ubuntu 24.04 / 26.04

Cài gói phụ thuộc (Serial + `zenity` / `libnotify-bin` để hiện hộp thoại cảnh báo desktop):
```bash
sudo apt update && sudo apt install -y python3-serial zenity libnotify-bin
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

---

## 4. Theo dõi RPM quạt qua dòng lệnh (`p40-smi`)

Do `nvidia-smi` không hỗ trợ nhận RPM từ phần cứng ngoài, bạn có thể cài `p40-smi` để xem gộp thông số GPU của `nvidia-smi` cùng **RPM, Duty %, Tap, Relay và trạng thái quạt**:

```bash
sudo ln -sf /home/hieutt/Documents/free-cad/nvidia-p40/driver/host/p40_smi.py /usr/local/bin/p40-smi
```

Sử dụng:
```bash
p40-smi          # Xem 1 lần
p40-smi -l 1     # Cập nhật liên tục mỗi 1 giây
p40-smi -l 1 --clear
```
