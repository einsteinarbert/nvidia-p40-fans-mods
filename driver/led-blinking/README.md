> để nhấp nháy 1 LED nối qua 2 chân IO (`13` và `12`) trên Arduino Uno.

### Cách đấu dây
- **Chân `13` (`PIN_POS`)** → điện trở **220Ω – 330Ω** → **chân dương (`+`, chân dài)** của LED.
- **Chân âm (`-`, chân ngắn)** của LED → **Chân `12` (`PIN_NEG`)** (giữ mức `LOW` làm GND).

> [!WARNING]
> Chân IO của Arduino Uno xuất áp **5V** (không phải 3V). Bạn nên mắc nối tiếp điện trở **220Ω – 330Ω** để tránh quá dòng làm cháy LED 3V hoặc hỏng chân IO của board.

Khi nạp code xong, đèn **`L`** tích hợp ở chân `13` trên mạch Uno cũng sẽ nhấp nháy cùng nhịp 0.5 giây để bạn dễ kiểm tra. *(Nếu ý bạn là điều khiển **2 con LED riêng** trên 2 chân IO nối về `GND`, báo mình để mình đổi lại nhé.)*