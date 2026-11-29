# Điêu khiển quạt với nvidia-smi

## Chuẩn bị
- Quạt 3 pin: GND, VCC 12v, Tach
- mạch điều khiển quạt qua điện áp, nhận tín hiệu cảm biến nhiệt 10k
- X9C103S Digital Potentiometer Board Module DC3V-5V for Arduino
```
Supply voltage: 3V-5V

Chip: X9C103S

PCB board size: 2.7 * 1.3CM

10K span potentiometer.

Potentiometer center tap between 0-10k slide in total 100 (potentiometer wiper typical impedance 40 ohms)

VL and VH digital potentiometer sliding rheostat port corresponding to the low-end and high-end, allowing the input voltage range -5V to + 5V.
```
    - cách chân input:
        + GND, U.D, NC, CS, VCC(3-5V)
        + các chân output: VH(0-5V), VW, VL(-5V-0)
- Adruino Uno
- OS: ubuntu 24.04, 26.04
## Software requirement
- Nhận tín hiệu nhiệt độ card từ Nvidia-smi
- Điều khiển biến trở điện tử để mô phỏng cảm biến nhiệt của mạch điều tốc quạt 12V như mô tả bên trên
- điều tốc phải mươt mà (ví dụ điều khiển PIC)
- giao tiếp Arduino Uno => PC bằng usb UART

## Hardware requirement
- vẽ sơ đồ đấu điện sao cho:
    - có cầu trì ngắt điện 12V
    - khi không có tín hiệu từ adruino, quạt mặc định chạy 12v (tối đa)
