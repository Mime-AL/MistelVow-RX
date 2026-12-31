# MistelVow-RX 功能说明

目标芯片：ESP32-C5（RISC-V，ESP-IDF v6.1.1)。本项目为 ESP-NOW 接收端（RX)，
由官方 esp_now 示例精简而来，目前包含：ESP-NOW 明文广播接收 + EPS-Now 协议解码
（HMAC-SHA256 校验 + 防重放）、SSD1306 OLED 显示、NVS 配置存储、三键菜单设置（含 PSK 热点配网）。

## 1. ESP-NOW 接收（仅接收，明文广播）

`main/espnow_example_main.c` / `main/espnow_example.h`

- 从官方示例中删除了全部发送逻辑，只保留接收路径
- WiFi 初始化（STA 模式，信道来自 NVS 配置经 `radio_channel_snap()` 校验后的有效信道）→ `esp_now_init()` → 只注册 `esp_now_register_recv_cb`
- **添加广播地址（FF:FF:FF:FF:FF:FF）为唯一 peer**（不加密，channel 跟随接口），用于 pin 住 PHY 速率；不设置 PMK/LMK，明文广播无需加密
- **PHY 速率固定为 HT20 MCS3 LGI**（`WIFI_PHY_RATE_MCS3_LGI`，长保护间隔 800ns：2.4G 26 Mbps / 5G 54 Mbps），通过 `esp_now_set_peer_rate_config()` 在启动时和每次切信道后重新下发
- 接收回调把数据拷贝后投入队列，由 `example_espnow_task`（4KB 栈）调用 `bcast_parse_frame()` 做 EPS-Now 协议解码（见第 2 节），再经防重放检查后按本机分组（`pch`）输出日志
- 对外接口：
  ```c
  uint8_t example_wifi_channel(void);              // NVS 配置信道，吸附到合法组合
  esp_err_t example_espnow_start(void);             // 幂等启动（队列/任务只建一次，含广播 peer + MCS3 LGI 速率配置）
  void example_espnow_stop(void);                   // 删广播 peer + esp_now_deinit()，队列/任务保留
  esp_err_t example_espnow_apply_channel(uint8_t ch);// 立即切换射频信道并同步广播 peer 信道 + MCS3 LGI 速率（菜单保存后调用）
  ```

## 2. EPS-Now 广播协议解码

`main/broadcast.c` / `main/broadcast.h`，协议格式见 `docs/BroadcastProtocol.xlsx`，与 TX 端
（`MistelVow-TX/main/broadcast.c` 的 `bcast_build_frame`）位级一致。帧 = 载荷 + HMAC，位序为每字节 MSB-first：

| 位偏移 | 位数 | 含义 |
|---|---|---|
| 0–3 | 4 | Device ID（0–15） |
| 4–15 | 12 | Epoch 低 12 位 |
| 16–23 | 8 | Counter（每次发送递增，8bit 回绕） |
| 24 | 1 | GRO：1 = 带 5 字节功率载荷（共 9 字节），0 = 短载荷（共 4 字节） |
| 25–29 | 5 | CH A–E on/off（1 = 开） |
| 30 | 1 | flash：0 = 触发闪光，1 = 不闪光只设置参数 |
| 31 | 1 | 固定 0 |
| 32–71 | 40 | Byte5–9，每通道 1 字节功率 `[fine:2][lamp:1][coarse:5]`（仅 GRO=1） |
| 之后 | 80 | HMAC-SHA256(PSK, 载荷) 截断 10 字节 |

帧总长：GRO=0 为 14 字节，GRO=1 为 19 字节。

解码流程（`bcast_parse_frame`）：

1. 长度必须是 14 或 19，且与 GRO 位一致，否则丢弃
2. 用 NVS `psk`（20 字符 base62，作为 HMAC 密钥）通过 PSA Crypto（`psa_mac_verify`，需先 `psa_crypto_init()`）验证截断 10 字节 HMAC，失败丢弃（`Bad frame`）
3. 校验通过后解析全部字段到 `bcast_frame_t`

防重放（`handle_bcast_frame`，在 `espnow_example_main.c`）：

- **Epoch**：每 Device ID 一个槽位，持久化在 NVS `ep0…ep15`（见第 6 节）。收到帧的 epoch 与该 devid 已存值不同 → 新 epoch，`config_set_epoch()` 落盘并同步内存，重置该 devid 的 counter
- **Counter**：只放在 RAM 的 16 个槽位 `s_last_counter[]`（不写 NVS，避免磨损）。同一 epoch 内要求 counter 严格递增（8bit 回绕感知：`(int8_t)(new - old) > 0`），否则判定为重放/乱序，丢弃（`Replay dropped`）。重启后同 epoch 的首帧直接采纳其 counter（`s_counter_seen[]` 标志）

接口：

```c
uint32_t bcast_get_bits(const uint8_t *buf, int bit_offset, int num_bits); // MSB-first 位提取
int bcast_parse_frame(const uint8_t *data, int len,
                      const uint8_t psk[BCAST_PSK_LEN], bcast_frame_t *out); // 0 成功 / -1 失败
```

收到合法且新鲜的帧后，按本机 `proto_channel`（菜单 GROUP，0–4 = CH A–E）取对应通道的
on/off 与功率（GRO=1 且本组 on 时），串口日志形如：
`BCAST dev=3 ep=17 cnt=42 gro=1 flash=0 ch=11010 grp=C:ON from aa:bb:...` 及 `grp C power: coarse=7 fine=1 lamp=0`。

## 3. 合法 频率+信道 组合

`main/radio_channel.c/h`，取自 `docs/RadioChannel.md`：

- 2.4G：信道 1–13；5G：36/40/44/48/149/153/157/161/165（刻意避开 DFS 信道 52–144，防止雷达检测造成的突发延迟）
- 接口：`radio_channel_valid / radio_channel_count / radio_channel_at / radio_channel_snap`
- 菜单里 BAND/CHAN 只在这些组合内循环；WiFi 启动和切换信道时用 `radio_channel_snap()` 兜底

## 4. SSD1306 OLED 显示（0.91 寸 128x32，I2C）

`main/ssd1306.c` / `main/ssd1306.h`，字体 `main/font16x16.c` / `main/font16x16.h`

### 硬件连接

| OLED | ESP32-C5 |
|---|---|
| VCC | 3.3V |
| GND | GND |
| SDA | IO8 |
| SCL | IO9 |

I2C0，7bit 地址 `0x3C`，100kHz（SSD1306 标准模式），开内部上拉；模块建议外加 4.7k 上拉到 3.3V。
`OLED_RST_GPIO` 宏默认 -1（不使用 RST）；模块若有 RST 引脚接了某个 IO，改该宏后初始化时会产生 10ms 复位脉冲。

### 驱动特性

- 初始化序列与厂商 0.91 寸 C51 IIC 例程一致：对比度 0xFF、`0xD5 0xF0`、`0xD9 0x22`、`0xDB 0x49`、电荷泵 `0x8D 0x14`、`0xA1`/`0xC8`、`0xDA 0x02`（32 行）
- 刷屏用 page 寻址模式：每页 `0xB0+page, 0x00, 0x10` 定位后发 128 字节，共 4 页
- 512 字节帧缓存，控制字节 0x00=命令 / 0x40=数据
- 亮度（对比度）可运行时调节：`0x81 SET CONTRAST`，0x00–0xFF，宏 `OLED_CONTRAST_FULL=0xFF`、`OLED_CONTRAST_DIM≈5%`；`0xAE/0xAF` 控制面板关/开（GDDRAM 保留）

### 显示接口

文本网格为 2 行 × 8 列，每格 16x16 像素，正好铺满 128x32（页对齐，整字节搬移）：

```c
esp_err_t oled_init(void);                                   // 初始化 I2C + SSD1306
esp_err_t oled_clear(void);                                  // 清屏（帧缓存 + 面板）
esp_err_t oled_flush(void);                                  // 帧缓存推屏
esp_err_t oled_set_char(uint8_t row, uint8_t col, char c, bool inverse); // (row 0..1, col 0..7) 放一个字符
esp_err_t oled_write_line(uint8_t row, const char *str);     // 整行写入，最多 8 字符，不足补空格，自动刷新
esp_err_t oled_draw_char(int x, int y_page, char c, bool inverse);       // 底层像素级接口
esp_err_t oled_set_contrast(uint8_t level);                  // 0x81 亮度 0x00..0xFF（越大越亮）
esp_err_t oled_display_on(bool on);                         // 0xAF 开屏 / 0xAE 熄屏（GDDRAM 保留）
```

### 字体

- 字体表 `font16x16[2][95][32]`：95 个可打印 ASCII（0x20–0x7E），每个字形 32 字节（16 列 × 2 页字节，列优先，bit i = 行 i）
- `[0]` 为阳码（亮字黑底），`[1]` 为阴码（整格取反，白底黑字，用于高亮/选中）
- 字模由 `gen_font.py` 生成：使用 `docs/` 下的 BDF/PCF 位图字体（当前为 Terminus 16px Bold `ter-u16b.bdf`），FreeType 1:1 渲染，无抗锯齿、无毛刺；若 `docs/` 下没有位图字体则直接报错退出（无 TTF fallback）
- 换字体：把新的 `.bdf`/`.pcf` 放进 `docs/`，在项目根目录执行 `python gen_font.py` 重新生成 `main/font16x16.c/h`，并得到 `font_preview.png`（128x32 面板 4 倍放大预览图）

## 5. 三键菜单设置

`main/keypad.c/h` + `main/settings_menu.c/h` + `main/psk_ap.c/h`

### 按键（内部上拉，按下 = 低电平）

| 按键 | GPIO | 作用 |
|---|---|---|
| 下键 | IO1 | 菜单/编辑中向下移动、减值（按住自动重复：600ms 后每 150ms 一次） |
| 中键 | IO2 | 短按选中/确认；长按（≥1000ms）退出到正常模式 |
| 上键 | IO3 | 菜单/编辑中向上移动、增值（同样自动重复） |

- `keypad_init()` 配置三个 GPIO 为输入 + 内部上拉，启动 10ms 轮询任务；电平连续稳定 30ms（3 个 tick）才认定，基于时间戳消抖
- 中键区分短长按：按住满 1000ms 立即发 `KEY_ACTION_LONG`，松开且未触发 long 才发短按 `KEY_ACTION_PRESS`
- 按键事件经队列发给 `settings_menu` 的 UI 任务

### 菜单状态机（2 行 ×8 列 OLED）

- **正常模式**：第一行 `MSTVW-RX`，第二行 `C<信道> G<分组>`（如 `C6 GA`）。短按中键进入菜单
- **菜单浏览**：第一行 `>BAND` 等（`>` 标记当前项，**全部不反色**），第二行当前值。上下键循环切换 5 个选项
- **编辑（选中）**：短按中键进入，**设置项两行反色显示**；上下键调值（循环）；短按中键保存回菜单；长按中键保存并回正常模式
- **菜单浏览态长按中键**：保存并回正常模式
- 菜单项：
  | 项目 | 含义 | 取值 |
  |---|---|---|
  | `BAND` | 无线电频道（频段） | `2.4G` / `5G`，切换时信道自动吸附到该频段合法值 |
  | `CHAN` | 信道号 | 仅在当前频段的合法组合内循环（见第 3 节） |
  | `GROUP` | 协议分组（协议 Channel `pch`） | `A`–`E`（pch 0–4) |
  | `PROT` | 输出协议 Protocol | `G1` / `G2`，目前只在屏幕显示，暂无输出功能 |
  | `PSK` | HMAC PSK 网页配置 | 选中后进入热点配网模式 |
  | `TMOUT` | 屏幕休眠超时（分钟） | `OFF`（0，不休眠）/ `1MIN`–`10MIN`，循环 |
- 保存：三个保存点统一走 `save_and_apply()`——`config_save()` 全量落盘 NVS，并立即 `example_espnow_apply_channel()` 切换射频信道，**BAND/CHAN 修改即时生效**，无需重启

### 屏幕休眠

- `TMOUT` 设置无按键操作的休眠超时（分钟，0 = 关闭）。UI 任务非 PSK 态每 1s 检查一次空闲时间（tick 差值，回绕安全）
- 空闲达到 `TMOUT` 分钟 → 亮度降到 5%（`oled_set_contrast(OLED_CONTRAST_DIM)`，即 0x81 写约 0x0C）
- 再过 2 分钟（`SLEEP_OFF_EXTRA_MS`）→ `oled_display_on(false)`（0xAE 熄屏，GDDRAM 保留，唤醒后显示最新内容）
- **任意按键唤醒**：重开面板（0xAF）+ 恢复全亮度（0xFF），并重置空闲计时；进入 PSK 配网态也会强制唤醒且休眠期间不生效

### PSK 热点配网

选中 `PSK` 后：

1. 停 ESP-NOW，WiFi 切到 AP 模式：SSID `MSTVW-RX`（8 字符，正好一行 OLED)，WPA2 密码为 `esp_random()` 生成的**随机 8 位 base62 字符串，显示在 OLED 第二行**（只在屏幕上显示）
2. 起 80 端口 HTTP 服务器：`GET /` 返回表单——**4 个输入框，每框 5 字符**（4×5=20，输满自动跳下一框，方便核对）；`POST /psk` 校验每段恰好 5 个 base62 字符后拼接为 20 位 PSK 写入 NVS（兼容单个 `psk=` 20 字符字段）
3. 手机/电脑连 AP 后浏览器访问 **`http://192.168.4.1/`** 填写提交
4. OLED 第一行**滚动显示配网 IP** `192.168.4.1`（每 900ms 滚动一格，循环），第二行显示 8 位密码；长按中键退出：停 httpd、恢复 STA + 配置信道、重启 ESP-NOW，回到正常模式

## 6. NVS 配置存储

`main/nvs_config.c` / `main/nvs_config.h`，namespace `mistelvow`

| 键 | 类型 | 内容 | 默认值 |
|---|---|---|---|
| `band` | u8 | ESP-NOW 频段：0=2.4G，1=5G | 0（2.4G） |
| `chan` | u8 | ESP-NOW 信道（须为合法组合，否则启动时吸附） | `CONFIG_ESPNOW_CHANNEL` |
| `pch` | u8 | 协议 Channel（1 byte，菜单显示为 Group A–E） | 0 |
| `prt` | u8 | 输出协议 Protocol：0=G1，1=G2（菜单 PROT 项） | 0（G1） |
| `tmo` | u8 | 屏幕休眠超时（分钟），0 = 不休眠，最大 10（菜单 TMOUT 项） | 5 |
| `psk` | string(21) | HMAC PSK，20 字符 base62 + NUL，解码时作为 HMAC-SHA256 密钥（取前 20 字节） | `0123456789ABCDEFGHIJ` |
| `ep0`…`ep15` | u16 ×16 | 每个 Device ID 的 Epoch，线上为 12bit，存储掩码 14bit（0x3FFF），协议层写入 | 全 0 |

接口：

```c
esp_err_t config_load(rx_config_t *cfg);             // 全量加载，缺失键自动用默认值，首次启动不报错
esp_err_t config_save(const rx_config_t *cfg);       // 全量保存（菜单确认/退出、网页提交 PSK 时调用）
esp_err_t config_set_epoch(uint8_t idx, uint16_t e); // 单独写 epoch_0..15（收到新 epoch 的广播帧时调用）
esp_err_t config_get_epoch(uint8_t idx, uint16_t *e);// 单独读
```

- 协议层只在 **epoch 变化** 时写一次 `ep<devid>`；counter 只在 RAM 中维护（16 槽），不写 NVS

- `psk` 加载时校验长度（21 含 NUL）和 base62 字符集，非法自动回退默认值
- `pwr_coarse`（pwc）/ `pwr_fine`（pwf）**不持久化**，只保存在内存的 `rx_config_t` 中，重启后回到默认值 7 / 0
- `app_main` 在 `nvs_flash_init()` 之后调用 `config_load()`，串口打印加载结果
- 菜单保存策略：改动先只改内存中的 `s_rx_config`，在确认/退出菜单时才 `config_save()` 全量提交

## 7. 启动流程（app_main）

```
nvs_flash_init()
  → psa_crypto_init()                    // HMAC-SHA256 验签需要（EPS-Now 协议）
  → config_load()                        // NVS 配置
  → oled_init()                          // I2C + SSD1306
  → example_wifi_init()                  // WiFi STA，信道 = radio_channel_snap(NVS band/chan)
  → example_espnow_start()               // ESP-NOW 接收（广播 peer + HT20 MCS3 LGI 速率，接收任务 + 队列，任务内解码）
  → settings_menu_start(&cfg, keypad_init())  // 三键菜单 + OLED UI 任务
```

## 8. 文件结构

```
MistelVow-RX/
├── gen_font.py                  # 字模生成脚本（项目根目录运行: python gen_font.py）
├── font_preview.png             # 128x32 面板预览图（4 倍放大）
├── docs/
│   ├── FEATURES.md              # 本文档
│   ├── RadioChannel.md          # 合法 频率+信道 组合表（避开 DFS)
│   ├── ter-u16b.bdf             # Terminus 16px Bold 位图字体（字模来源）
│   └── BroadcastProtocol.xlsx   # 协议文档
└── main/
    ├── espnow_example_main.c/h  # ESP-NOW 接收 + WiFi/信道管理 + 防重放 + app_main
    ├── broadcast.c/h            # EPS-Now 广播协议解码（位提取 + HMAC 校验 + 字段解析）
    ├── ssd1306.c/h              # SSD1306 I2C 驱动
    ├── font16x16.c/h            # 16x16 阴阳码字体表（gen_font.py 生成）
    ├── nvs_config.c/h           # NVS 配置存储
    ├── radio_channel.c/h        # 合法 频率+信道 组合（RadioChannel.md）
    ├── keypad.c/h               # IO1/2/3 三键，内部上拉 + 消抖 + 短长按
    ├── settings_menu.c/h        # 菜单状态机 + OLED 显示 + 保存即时生效
    ├── psk_ap.c/h               # PSK 配网热点 + HTTP 表单服务器
    ├── CMakeLists.txt
    └── Kconfig.projbuild        # ESPNOW 参数（信道默认值等；PMK/LMK 已不使用）
```

## 9. 编译烧录

```powershell
# 激活 IDF 环境后
idf.py build
idf.py -p COMx flash monitor
```

串口应看到 `ssd1306: SSD1306 ready at 0x3C, 100000 Hz`、`nvs_config: config loaded: ...`、
`keypad ready: down=IO1 mid=IO2 up=IO3 (internal pull-up)` 与 `settings menu ready`，
屏幕显示 `MSTVW-RX` / `C<信道> G<分组>`。

## 10. 待办

- OLED 正常模式显示协议数据（解码后的 devid/epoch/分组功率等，目前只打串口日志）
- 按 `flash` 位与 `protocol`（G1/G2）实现实际输出动作（触发闪光 / 只设置参数）
