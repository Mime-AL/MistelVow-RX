# MistelVow-RX

ESP32-C5 ESP-NOW 接收端（RX），接收并解码 EPS-Now 广播协议，带 OLED 显示与三键菜单设置。

| Supported Targets | ESP32-C5 |
| ----------------- | -------- |

## 功能概览

- **ESP-NOW 明文广播接收**：只保留接收路径，广播地址为唯一 peer，PHY 速率固定为 HT20 MCS3 LGI（2.4G 26 Mbps / 5G 54 Mbps）
- **EPS-Now 协议解码**：HMAC-SHA256 校验（PSA Crypto）+ 防重放（epoch 持久化到 NVS，counter 在 RAM 中严格递增）
- **SSD1306 OLED 显示**：0.91 寸 128x32 I2C 屏（SDA=IO8, SCL=IO9），2 行 × 8 列 16x16 字体
- **三键菜单设置**：IO1/IO2/IO3，支持 BAND / CHAN / GROUP / PROT / PSK / TMOUT 六项设置，保存即时生效
- **PSK 热点配网**：选中 PSK 后开启 AP 模式（SSID `MSTVW-RX`），手机浏览器访问 `http://192.168.4.1/` 填写 20 位 PSK
- **NVS 配置存储**：频段、信道、分组、协议、屏幕超时、PSK、各设备 epoch 全部持久化
- **屏幕休眠**：无操作超时后自动降亮度、熄屏，任意按键唤醒

## 硬件连接

| 模块 | ESP32-C5 |
| --- | --- |
| OLED SDA | IO8 |
| OLED SCL | IO9 |
| 下键 | IO1 |
| 中键 | IO2 |
| 上键 | IO3 |

## 合法 频率+信道 组合

- **2.4G**：信道 1–13
- **5G**：36 / 40 / 44 / 48 / 149 / 153 / 157 / 161 / 165（避开 DFS 信道 52–144）

## 编译烧录

```powershell
# 激活 ESP-IDF 环境后
idf.py build
idf.py -p COMx flash monitor
```

## 菜单操作

| 按键 | GPIO | 作用 |
| --- | --- | --- |
| 下键 | IO1 | 向下移动 / 减值（按住自动重复） |
| 中键 | IO2 | 短按选中/确认；长按（≥1s）退出到正常模式 |
| 上键 | IO3 | 向上移动 / 增值（按住自动重复） |

菜单项：`BAND`（2.4G/5G）、`CHAN`（信道）、`GROUP`（A–E）、`PROT`（G1/G2）、`PSK`（网页配网）、`TMOUT`（屏幕休眠 0–10 分钟）。

## 文件结构

```
MistelVow-RX/
├── gen_font.py                  # 字模生成脚本
├── docs/
│   ├── FEATURES.md              # 详细功能说明
│   ├── RadioChannel.md          # 合法频率+信道表
│   └── ter-u16b.bdf             # Terminus 16px Bold 位图字体
└── main/
    ├── espnow_example_main.c/h  # ESP-NOW 接收 + 防重放 + app_main
    ├── broadcast.c/h            # EPS-Now 广播协议解码
    ├── ssd1306.c/h              # SSD1306 I2C 驱动
    ├── font16x16.c/h            # 16x16 字体表
    ├── nvs_config.c/h           # NVS 配置存储
    ├── radio_channel.c/h        # 合法频率+信道
    ├── keypad.c/h               # 三键输入
    ├── settings_menu.c/h        # 菜单状态机 + OLED UI
    └── psk_ap.c/h               # PSK 配网热点 + HTTP 服务器
```

## 相关项目

- [MistelVow-TX](https://github.com/Mime-AL/MistelVow-TX) — 发射端
