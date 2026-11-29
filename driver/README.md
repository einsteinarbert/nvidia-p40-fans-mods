# Hướng dẫn kết nối Arduino Uno trên Ubuntu 24.04

Ubuntu 24.04 đã tích hợp sẵn driver trong kernel cho Arduino Uno:
- **Uno chính hãng** (`cdc_acm`): `/dev/ttyACM0`
- **Uno clone chip CH340** (`ch341`): `/dev/ttyUSB0`

Nếu Arduino IDE không thấy cổng hoặc báo lỗi khi nạp code, thực hiện các bước sau:

## 1. Kiểm tra nhận diện USB

Cắm board và chạy lệnh:
```bash
lsusb
ls -l /dev/ttyACM* /dev/ttyUSB* 2>/dev/null
```
- Nếu `lsusb` không hiện thiết bị mới, hãy thử đổi cáp USB (tránh cáp chỉ sạc) hoặc đổi cổng USB.

## 2. Cấp quyền cổng Serial (bắt buộc)

Thêm user vào nhóm `dialout` để tránh lỗi `Permission denied`:
```bash
sudo usermod -aG dialout $USER
```
> **Lưu ý:** Cần **đăng xuất và đăng nhập lại** (hoặc khởi động lại máy) để thay đổi có hiệu lực.

## 3. Sửa lỗi mất cổng trên Uno clone CH340 (do `brltty`)

Dịch vụ `brltty` mặc định trên Ubuntu thường chiếm quyền chip CH340 khiến `/dev/ttyUSB0` tự biến mất. Kiểm tra bằng:
```bash
sudo dmesg | grep -iE "ch341|brltty|ttyUSB|ttyACM"
```
Nếu thấy `brltty` xung đột với `ch341`, gỡ `brltty` (nếu không dùng màn hình chữ nổi Braille) rồi cắm lại board:
```bash
sudo apt remove -y brltty
```

## 4. Thiết lập trong Arduino IDE

- **Board:** `Tools → Board → Arduino AVR Boards → Arduino Uno`
- **Port:** `Tools → Port → /dev/ttyACM0` (hoặc `/dev/ttyUSB0`)

**Lưu ý cài đặt IDE trên Ubuntu 24.04:**
- Nếu chạy bản **AppImage** tải từ `arduino.cc`, cần cài thêm FUSE:
  ```bash
  sudo apt install -y libfuse2t64
  ```
- Nếu dùng bản **Snap** và không thấy cổng serial, nên chuyển sang bản **AppImage** hoặc **ZIP** chính thức.

## 5. Trường hợp thiếu module kernel (hiếm gặp)

Nếu `dmesg` không tự nạp driver, chạy:
```bash
sudo modprobe cdc_acm ch341
```
Nếu báo thiếu module, cài thêm gói mở rộng kernel:
```bash
sudo apt update && sudo apt install -y linux-modules-extra-$(uname -r)
```
