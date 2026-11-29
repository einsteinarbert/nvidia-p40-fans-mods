# Sơ đồ đấu nối phần cứng & Mạch an toàn (Failsafe 12V)

Tài liệu này mô tả cách đấu nối **Arduino Uno + X9C103S + Mạch điều tốc 12V (cảm biến 10kΩ) + Quạt 3-pin** kèm **cầu chì 12V** và **mạch failsafe mặc định 12V MAX** khi không có tín hiệu từ Arduino.

---

## 1. Lưu ý an toàn bắt buộc trước khi đấu

1. **Chân `NC` trên module X9C103S thực chất là `INC` (Increment)** — cần nối vào chân digital của Arduino, **không** bỏ trống.
2. **Kiểm tra điện áp cổng cảm biến 10kΩ trước khi nối X9C103S:**
   - Cấp nguồn 12V cho mạch điều tốc (chưa cắm X9C103S), dùng đồng hồ VOM đo 2 chân cắm cảm biến nhiệt.
   - X9C103S chỉ chịu được điện áp trên `VH`, `VW`, `VL` trong khoảng **`-5V` đến `+5V`** so với `GND` của nó.
   - Nếu đo thấy điện áp ≤ `5V` (thường là `3.3V` hoặc `5V`) → đấu được trực tiếp. Nếu > `5V` → **không đấu trực tiếp**, phải dùng mạch phân áp hoặc cách ly.
3. **Kiểm tra kiểu điều khiển của mạch điều tốc (High-side hay Low-side):**
   - Đo thông mạch giữa chân `GND` nguồn 12V với chân `Fan -` (cực âm ra quạt) trên mạch điều tốc:
     - Nếu `Fan -` thông thẳng ra `GND` → mạch điều chỉnh phía **`+12V` (High-side)** *(dùng phương án A bên dưới)*.
     - Nếu `Fan +` thông thẳng ra `+12V` → mạch điều chỉnh phía **`GND` (Low-side)** *(dùng phương án B bên dưới)*.

---

## 2. Sơ đồ khối tổng thể (Kèm cầu chì & Failsafe Relay 5V)

Nguyên lý failsafe: dùng **Module Relay 5V (1 kênh, kích mức CAO / High-level trigger)**:
- Khi **mất điện Arduino / đang boot / treo / mất tín hiệu `nvidia-smi`**, chân điều khiển Relay ở mức `LOW` → Relay ở tiếp điểm **NC (Thường đóng)** → Quạt nhận **trực tiếp 12V (chạy 100% MAX)**.
- Khi **Arduino nhận đều dữ liệu nhiệt độ hợp lệ**, chân Relay kéo lên `HIGH` → Relay chuyển sang **NO (Thường mở)** → Quạt chạy qua **mạch điều tốc**.

```text
+12V PSU ──[ Cầu chì 3A–5A ]──┬──────────────────────────────────┐
                              │                                  │
                              ▼                                  ▼
                    [ Mạch điều tốc 12V ]               Relay Chân NC (Thường đóng)
                     │        │        │                         │
           Cảm biến  │        │ Out+   │ Out-                    │
           10kΩ (2p) │        │        ▼                         │
              │      │        │     (GND / Fan-)                 │
              │      │        ▼                                  │
              │      │   Relay Chân NO ──► [ Relay COM ] ◄───────┘
              │      │                         │
              │      │                         ▼
              │      │                    Quạt +12V (Dây đỏ/vàng)
              │      │                    Quạt GND  (Dây đen) ───► GND 12V
              │      │                    Quạt Tach (Dây xanh) ──► [Diode 1N4148*] ──► Arduino D2 (đo RPM)
              ▼      ▼
         [ X9C103S: VW & VL ]
```
*(Sơ đồ trên áp dụng cho **Phương án A - mạch điều tốc High-side**; nếu mạch là **Low-side**, đổi Relay sang cắt/nối dây `Quạt -`: `COM → Quạt -`, `NC → GND 12V`, `NO → Out - của mạch điều tốc`, còn `Quạt +` nối thẳng sau cầu chì `+12V`.)*

---

## 3. Bảng nối dây chi tiết

### A. Arduino Uno ↔ Module X9C103S
| Chân Arduino Uno | Chân X9C103S | Ghi chú |
|---|---|---|
| `5V` | `VCC` | Nguồn nuôi X9C103S |
| `GND` | `GND` | Mass chung |
| `D8` | `CS` | Chip Select (tích cực mức LOW) |
| `D9` | `INC` *(trên mạch hay ghi nhầm là `NC`)* | Xung bước (sườn xuống) |
| `D10` | `U/D` | Hướng tăng/giảm điện trở |

### B. Arduino Uno ↔ Relay 5V & LED báo trạng thái
| Chân Arduino Uno | Kết nối | Ghi chú |
|---|---|---|
| `5V` | `VCC` Relay | Nguồn cuộn hút Relay |
| `GND` | `GND` Relay | Mass chung |
| `D7` | `IN` Relay | Kích mức `HIGH` để cho phép điều tốc; `LOW` = bypass 12V MAX |
| `D13` (`LED_BUILTIN`) | *(Có sẵn trên board)* | Sáng/nháy chậm = Bình thường; Nháy nhanh = Failsafe |

> **Lưu ý nếu dùng Relay kích mức THẤP (Low-level trigger):**
> Chỉnh jumper trên module Relay sang `HIGH`, hoặc sửa `#define RELAY_ACTIVE_HIGH false` trong code Arduino. Lưu ý: nếu dùng loại kích `LOW` thuần (không có opto/jumper), khi Arduino mất nguồn thì chân IO thả nổi vẫn an toàn về `NC`, nhưng lúc Arduino đang boot cần đảm bảo không vô tình kéo xuống `LOW`. Khuyên dùng **Relay kích `HIGH`** với điện trở kéo xuống `10kΩ` từ `D7` xuống `GND` để chắc chắn tuyệt đối.

### C. X9C103S ↔ Cổng cảm biến nhiệt 10kΩ (Mạch điều tốc)
Đấu kiểu **biến trở 2 chân (Rheostat)**:
- Nối **`VH` chung với `VW`** → đưa vào **1 chân** của cổng cảm biến 10kΩ.
- Nối **`VL`** → đưa vào **chân còn lại** của cổng cảm biến 10kΩ (ưu tiên chân `GND`/mức áp thấp hơn của cổng cảm biến).
- Nếu cổng cảm biến có một chân nối `GND` của nguồn 12V, nối chung `GND` nguồn 12V với `GND` Arduino (kiểm tra kỹ trước bằng đồng hồ để tránh chập).

### D. Chân Tach (Tachometer) của quạt ↔ Arduino Uno (`D2`) — Đo RPM & Cảnh báo kẹt/cháy quạt
Chân **Tach** xuất xung vuông từ cảm biến Hall (thường **2 xung/vòng quay**) để đo RPM và phát hiện khi quạt bị kẹt/chết. Nếu không sử dụng, có thể để trống chân này và đặt `TACH_ENABLED = false` trong code Arduino.

| Chân Arduino Uno | Kết nối | Ghi chú |
|---|---|---|
| `D2` (`INT0`, bật `INPUT_PULLUP`) | Dây **Tach** của quạt *(qua diode bảo vệ)* | Đọc xung tốc độ quay (RPM) |
| `GND` | `GND` 12V của quạt | Cần chung mass để đo đúng xung Tach |

> [!WARNING]
> **Lưu ý an toàn bắt buộc khi đấu chân Tach:**
> 1. **Chỉ đấu khi mạch điều tốc là loại High-side (giảm áp phía `+12V`, chung `GND` 0V):** Nếu mạch điều tốc điều khiển phía **`GND` (Low-side)**, chân `GND` của quạt bị nâng áp lơ lửng khi giảm tốc → tín hiệu Tach sẽ bị sai/nhiễu và có thể đưa áp cao về Arduino, **không nên nối thẳng**.
> 2. **Kiểm tra điện áp chân Tach trước khi nối vào `D2`:** Phần lớn quạt PC dùng ngõ ra *open-collector* (chỉ kéo xuống `GND`), nhưng một số quạt server/công nghiệp có sẵn điện trở kéo lên **12V** bên trong. Dùng đồng hồ VOM đo giữa `Tach` và `GND` khi quạt chạy 12V:
>    - Nếu ≤ `5V`: nối qua điện trở bảo vệ `1kΩ` vào `D2`.
>    - Nếu > `5V` (ví dụ `12V`): **không nối trực tiếp!** Mắc thêm **1 diode chặn** (ví dụ `1N4148` hoặc `1N5819`): **Cathode (vạch trắng) hướng về dây `Tach` quạt, Anode hướng về `D2`** (Arduino bật `INPUT_PULLUP` 5V). Khi quạt kéo xuống `GND`, diode dẫn kéo `D2` về ~0V; khi quạt thả nổi lên `12V`, diode chặn ngược bảo vệ hoàn toàn cho `D2`.
> 3. **Ngưỡng điện áp tối thiểu của cảm biến Hall:** Nếu giảm áp quạt quá thấp (thường < `5V–6V`), cảm biến Hall bên trong quạt có thể mất nguồn hoạt động ổn định làm RPM đọc về `0` hoặc sai số. Hãy đặt `FAN_MIN_PCT` đủ cao để quạt quay ổn định.

---

## 4. Chọn cầu chì 12V
- Xem dòng định mức (`A`) ghi trên tem quạt (ví dụ quạt blower `BFB1012VH-AF00`).
- Chọn cầu chì ống thủy tinh hoặc cầu chì ô tô có dòng cắt khoảng **`1.5 ×` dòng định mức của quạt** (thường **3A – 5A** với quạt server 12V công suất cao), mắc nối tiếp ngay đầu dây `+12V` từ nguồn PSU trước khi vào cả mạch điều tốc lẫn chân `NC` của Relay.
