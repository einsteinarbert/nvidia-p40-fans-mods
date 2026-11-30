# Hướng dẫn Phần cứng, Cài đặt & Vận hành Quạt P40 (Arduino Uno + X9C103S + `nvidia-smi`)

Tài liệu tổng hợp duy nhất cho toàn bộ hệ thống điều tốc quạt 12V cho GPU NVIDIA Tesla P40:
- **Firmware Arduino:** [p40_fan_controller.ino](./p40_fan_controller/p40_fan_controller.ino)
- **Daemon Ubuntu (`nvidia-smi` → USB):** [p40_fan_daemon.py](./host/p40_fan_daemon.py)
- **CLI theo dõi giống `nvidia-smi`:** [p40_smi.py](./host/p40_smi.py)
- **Systemd service:** [p40-fan.service](./host/p40-fan.service)

---

## 1. Kiểm tra an toàn bắt buộc trước khi đấu

1. **Chân `NC` trên module X9C103S thực chất là `INC` (Increment):** phải nối vào `D9` của Arduino, **không** bỏ trống.
2. **Đo điện áp cổng cảm biến 10kΩ trước khi nối X9C103S:**
   - Cấp 12V cho mạch điều tốc (chưa cắm X9C103S), đo DC giữa 2 chân jack cảm biến nhiệt.
   - X9C103S chỉ chịu được `-5V` đến `+5V` trên `VH`/`VW`/`VL`. Nếu đo thấy `≤ 5V` (thường `3.3V` hoặc `5V`) → đấu được trực tiếp; nếu `> 5V` → phải qua mạch phân áp hoặc cách ly.
3. **Kiểm tra kiểu mạch điều tốc (High-side hay Low-side):**
   - Đo thông mạch giữa chân `IN-` (`GND` nguồn 12V) với chân `Out-` (`Fan-`) của mạch điều tốc:
     - Nếu thông thẳng (`0Ω`) → mạch **High-side** (điều chỉnh dây `+12V`, dùng **Phương án A**).
     - Nếu `IN+` (`+12V`) thông thẳng ra `Out+` (`Fan+`) → mạch **Low-side** (điều chỉnh dây `GND`, dùng **Phương án B**).
4. **Chọn cầu chì 12V:** chọn cầu chì có dòng cắt khoảng **`1.5 ×` dòng định mức trên tem quạt** (thường **3A – 5A** cho quạt blower 12V).

---

## 2. Sơ đồ đấu nối & Mạch an toàn (Failsafe 12V MAX)

Nguyên lý failsafe: dùng **Module Relay 5V** đặt jumper ở mức **`H` (HIGH)**:
- Khi **mất điện Arduino / đang boot / treo / chưa chạy script Ubuntu (`D7 = LOW`)**: Relay ở tiếp điểm **`NC`** → quạt nhận thẳng **12V (chạy 100% MAX)**.
- Khi **Ubuntu gửi đều `nvidia-smi` (`D7 = HIGH`)**: Relay đóng sang **`NO`** → quạt chạy êm qua **mạch điều tốc + X9C103S**.

### Phương án A — Mạch điều tốc High-side (phổ biến, chung `GND`)
*(Relay chỉ đóng cắt **duy nhất 1 dây `+12V`** của quạt.)*

```text
1) NGUỒN 12V & CẦU CHÌ:
   +12V PSU ──[ Cầu chì 3A–5A ]──┬──► Chân IN+  [ Mạch điều tốc 12V ]
                                 └──► Chân NC   [ Relay 5V ]

   GND PSU  ─────────────────────┬──► Chân IN-  [ Mạch điều tốc 12V ]
                                 ├──► Chân Out- [ Mạch điều tốc 12V ] *(nối chung GND)*
                                 ├──► Dây Âm (GND) của Quạt
                                 └──► GND Arduino Uno
   *(Nối chung Out-, dây Âm quạt và GND PSU cùng điểm giúp dòng chạy thẳng khi Relay ở NC mà không đi vòng qua mạch đồng của bo điều tốc.)*

2) CỤM TIẾP ĐIỂM RELAY (bên trái module — chỉ 1 dây dương cấp cho quạt):
   Chân NC  ◄── +12V trực tiếp (sau cầu chì)
   Chân NO  ◄── Chân Out+ của [ Mạch điều tốc 12V ]
   Chân COM ──► Dây Dương (+12V) của Quạt

3) CẢM BIẾN & TÍN HIỆU:
   Cổng cảm biến 10kΩ (2 chân) [ Mạch điều tốc ] ◄──► X9C103S (VH+VW và VL)
   Arduino (5V / GND / D7)     ──► Relay (DC+ / DC- / IN)
   Arduino (5V / GND / D8,9,10)──► X9C103S (VCC / GND / CS,INC,U/D)
   Dây Tach của Quạt           ──► (Tạm bỏ trống bọc cách điện; hoặc qua diode 1N4148 vào D2)
```

### Phương án B — Mạch điều tốc Low-side (chung `+12V`, điều chỉnh dây `GND`)
- Dây Dương (`+12V`) của Quạt nối thẳng với `Out+` của mạch điều tốc / sau **cầu chì `+12V`** (không qua Relay).
- Relay **`NC`** ← `GND PSU` (và `IN-` của mạch điều tốc).
- Relay **`NO`** ← chân `Out-` (`Fan-`) của mạch điều tốc.
- Relay **`COM`** → Dây Âm (`GND`) của Quạt.

### Bảng nối dây chi tiết

#### A. Arduino Uno ↔ X9C103S
| Arduino Uno | X9C103S | Ghi chú |
|---|---|---|
| `5V` | `VCC` | Nguồn nuôi X9C103S |
| `GND` | `GND` | Mass chung |
| `D8` | `CS` | Chip Select (tích cực `LOW`) |
| `D9` | `INC` *(hay ghi nhầm là `NC`)* | Xung bước |
| `D10` | `U/D` | Hướng tăng/giảm điện trở |

*Đấu X9C103S vào cổng cảm biến 10kΩ:* chập **`VH` với `VW`** vào 1 chân cổng cảm biến; **`VL`** vào chân còn lại (ưu tiên chân `GND`).

#### B. Arduino Uno ↔ Module Relay 5V (`SRD-05VDC-SL-C`, `5V DC - 220V AC`)
| Arduino Uno | Relay | Ghi chú |
|---|---|---|
| `5V` | `DC+` *(hoặc `VCC`)* | Nguồn **5V** nuôi cuộn hút *(không cấp 12V vào đây)* |
| `GND` | `DC-` *(hoặc `GND`)* | Mass chung |
| `D7` | `IN` | Cắm jumper ở chân **`H`** (`HIGH` để điều tốc, `LOW` = 12V MAX) |
| `D13` (`LED_BUILTIN`) | *(Có sẵn)* | Nháy chậm (1s) = đang nhận `AUTO`; nháy nhanh (0.15s) = `FAILSAFE` |

- Cụm `NO / COM / NC` cách ly hoàn toàn với cuộn hút `5V` và chịu tải tới `10A 30V DC` nên đóng cắt `12V` hoàn toàn bình thường.
- Nếu chỉ có con Relay rời 5 chân (không có bo mạch kích), **không** nối thẳng vào `D7` mà phải qua transistor NPN (`2N2222`/`S8050`) + trở `1kΩ` + diode chống xung ngược `1N4007`.

#### C. Arduino Uno (`D2`) ↔ Chân Tach quạt *(Tùy chọn đo RPM & cảnh báo kẹt quạt)*
- **Nếu chưa đấu dây Tach:** để trống chân `D2`, bọc cách điện dây Tach của quạt và đặt `const bool TACH_ENABLED = false;` ở dòng `33` trong [p40_fan_controller.ino](./p40_fan_controller/p40_fan_controller.ino#L33).
- **Nếu muốn dùng:** chỉ đấu khi mạch điều tốc là **High-side** (chung `GND`). Đo áp dây `Tach` với `GND` lúc quạt quay 12V:
  - Nếu `≤ 5V`: nối qua trở `1kΩ` vào `D2`.
  - Nếu `> 5V` (`12V`): **bắt buộc** mắc nối tiếp diode chặn thường như `1N4148` / `1N4007` / `1N5819` (**đầu vạch trắng/Cathode hướng về dây `Tach` quạt, đầu không vạch/Anode hướng về `D2`**). Không dùng Zener áp cao kiểu kẹp xuống `GND`.

---

## 3. Cài Arduino IDE trên Ubuntu 24.04 & Nạp firmware

1. **Cấp quyền cổng Serial (bắt buộc):**
   ```bash
   sudo usermod -aG dialout $USER
   ```
   *(Sau đó **đăng xuất và đăng nhập lại** để có hiệu lực.)*
2. **Nếu dùng Uno clone chip CH340 (`/dev/ttyUSB0`) bị mất cổng do `brltty`:**
   ```bash
   sudo dmesg | grep -iE "ch341|brltty|ttyUSB|ttyACM"
   sudo apt remove -y brltty   # Nếu thấy brltty xung đột với ch341
   ```
3. **Nếu chạy Arduino IDE bản AppImage trên Ubuntu 24.04:** cài thêm `sudo apt install -y libfuse2t64`. *(Tránh bản Snap nếu bị sandbox chặn cổng USB.)*
4. **Cài đặt bo điều tốc 9 LED (T3C FA01) & Nạp code ([p40_fan_controller.ino](./p40_fan_controller/p40_fan_controller.ino)):**
   - Gạt công tắc trên bo FA01 sang **`AUTO`**. Ở chế độ mặc định, bo FA01 chia 9 mức từ `25°C` (`< 25°C` tắt quạt) đến `45°C` (MAX). *(Lưu ý phần cứng: bo FA01 chịu dòng tối đa **`1.2A`**, kiểm tra tem quạt để tránh quá tải bo khi chạy lâu ở mức cao.)*
   - Firmware dùng **bảng 9 mức cứng** `LEVEL_TEMP[]` / `LEVEL_TAP[]` (có trễ `1.5°C` khi hạ nhiệt và dịch từng tap mượt `60ms / 180ms`):
     - `30°C → tap 99` · `35°C → tap 85` · `40°C → tap 75` · `45°C → tap 67` · `50°C → tap 59` · `60°C → tap 54` · `70°C → tap 50` · `75°C → tap 46` · `80°C → tap 41`.
   - Chọn **Tools → Board → Arduino Uno**, **Tools → Port → `/dev/ttyACM0`** (hoặc `/dev/ttyUSB0`), rồi bấm **Upload**. *(Mặc định `TACH_ENABLED = false`; chỉ đổi thành `true` ở [dòng 33](./p40_fan_controller/p40_fan_controller.ino#L33) sau khi đã đấu dây Tach qua diode vào `D2`.)*
5. **Chỉnh tay trực tiếp từng mức nếu LED lệch:**
   - Mở Serial Monitor (`115200` baud, `Newline`), gửi thử `RAW:99`, `RAW:75`, `RAW:59`, `RAW:50`, `RAW:41` xem đèn LED trên bo sáng ở mức nào.
   - Sửa thẳng 9 con số trong mảng `LEVEL_TAP[NUM_LEVELS]` ở [dòng 48](./p40_fan_controller/p40_fan_controller.ino#L48) cho khớp từng đèn `1..9` trên bo rồi Upload lại. *(Lưu ý: `tap = 99` (`10 kΩ`) là mức điện trở tối đa của X9C103S.)*
   - Gửi `T:55` → Relay đóng `tách` (`relay=1`), quạt chạy êm; đợi quá `5s` không gửi gì → tự về `FAILSAFE` (`relay=0`, quạt lên 12V MAX).

---

## 4. Chạy Daemon `nvidia-smi` & Theo dõi (`p40-smi`)

> **Quan trọng:** Arduino **không tự đọc được `nvidia-smi`**. Phải chạy script Python trên Ubuntu để đọc `nvidia-smi` gửi sang Arduino qua USB. **Nhớ đóng Serial Monitor / Arduino IDE** trước khi chạy script để nhả cổng `/dev/ttyACM0`.

1. **Cài gói cần thiết trên Ubuntu:**
   ```bash
   sudo apt update && sudo apt install -y python3-serial zenity libnotify-bin
   ```

2. **Chạy thử trực tiếp và kiểm tra giao tiếp:**
   *(Thay `--gpu-match P40` bằng `--gpu 0` nếu đang test trên máy có card NVIDIA khác.)*
   ```bash
   python3 /home/hieutt/Documents/free-cad/nvidia-p40/driver/host/p40_fan_daemon.py --gpu-match P40 --verbose
   ```
   **Dấu hiệu chạy thành công:**
   - Terminal in đều mỗi giây `Sent: T:...` và `[Arduino] STAT,mode=AUTO,...,relay=1,...`.
   - Relay kêu **"tách"**, đèn `L` (`D13`) trên Arduino chuyển từ **nháy nhanh** sang **nháy chậm (1s/lần)**.

3. **Cài chạy ngầm tự động khi khởi động (`systemd`):**
   ```bash
   sudo cp /home/hieutt/Documents/free-cad/nvidia-p40/driver/host/p40-fan.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now p40-fan.service
   ```
   Xem log: `journalctl -u p40-fan.service -f`

4. **Theo dõi RPM & nhiệt độ bằng `p40-smi` (giống `nvidia-smi`):**
   *(Do `nvidia-smi` không nhận RPM từ thiết bị ngoài, dùng `p40-smi` để xem gộp cả GPU và quạt Arduino.)*
   ```bash
   sudo ln -sf /home/hieutt/Documents/free-cad/nvidia-p40/driver/host/p40_smi.py /usr/local/bin/p40-smi
   p40-smi -l 1 --clear
   ```

5. **Test dải nhiệt độ cao (`> 65°C`) không cần ép nóng GPU thật:**
   ```bash
   # Giả lập cố định 75°C
   python3 /home/hieutt/Documents/free-cad/nvidia-p40/driver/host/p40_fan_daemon.py --sim-temp 75 --stat-interval 1 --verbose

   # Quét tự động cả 9 mức 30 -> 80°C (và 88°C failsafe), mỗi nấc 6 giây
   python3 /home/hieutt/Documents/free-cad/nvidia-p40/driver/host/p40_fan_daemon.py --test-sweep --stat-interval 1 --verbose
   ```
   *(Nếu vẫn muốn ép tải nóng GPU thật trên Ubuntu: cài `sudo apt install -y glmark2` rồi chạy `glmark2 --run-forever`, hoặc dùng `gpu-burn` cho Tesla P40.)*
