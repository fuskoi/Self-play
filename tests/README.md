# 单模块测试工程（`tests/`）

每个子目录都是**独立 ESP-IDF 工程**，与根目录客流固件互不影响。  
引脚与主固件一致：`common/board_pins.h`。

**懒人方式（根目录编烧）：** `main/include/board_pins.h` 里  
`APP_RUN_TOF_PROBE=1` → 只跑双 ToF；`=0` → 整机。  
整机 `app_main` 备份在 `tests/ridership_full/`。

| 目录 | 测什么 | 通过标准 |
|------|--------|----------|
| `tof_probe/` | 双 VL53L5CX | 日志 `RESULT A=1 B=1`，距离随手变化 |
| `oled_probe/` | SSD1306 | 屏全亮/全灭闪烁 |
| `cam_viewer/` | GC0308 | 热点预览；`PID=0x9b` 即硬件 SCCB 通 |
| `buzzer_beep/` | 蜂鸣器 | 周期长响 + 三短声 |
| `lte_at/` | Air780E | 串口打印 `OK` / 模组信息 |
| `key_adc/` | ADC 按键 | 按下时 raw 进入 KEY1/KEY2 区间 |

主固件**已去掉 ToF 仿真**：传感器不通就不会假计数。  
按键阈值需按实际分压微调 `tests/key_adc` 里的区间。

---

## 通用烧录

```bash
cd tests/<工程名>
idf.py set-target esp32s3
idf.py build flash monitor
```

测完恢复整机：

```bash
cd ../..
idf.py build flash monitor
```

---

## 1. ToF（优先）

```bash
cd tests/tof_probe
idf.py set-target esp32s3
idf.py build flash monitor
```

接线：SDA6 / SCL5 / A_XSHUT44 / B_XSHUT7 / INT43 / 3V3 / GND  
会做 I²C scan + 双传感器初始化，并周期性打印中心区距离。

---

## 2. 相机

```bash
cd tests/cam_viewer
idf.py set-target esp32s3
idf.py build flash monitor
```

脚：`CAM_CTRL=45`、`XCLK=46`、`SCCB 42/41`、`PWDN=38`、`RESET=43`、`HREF=18`。  
通过：日志 `sensor PID=0x9b`；手机连热点 `Ridership-CAM` / `12345678`，打开 http://192.168.4.1  

若仍 `NOT_SUPPORTED`：量 2V8/1V5 与 SCCB，与整机结论相同（硬件不通）。

## 3. OLED

```bash
cd tests/oled_probe && idf.py set-target esp32s3 && idf.py build flash monitor
```

SDA6 / SCL5 / 3V3 / GND → 屏闪烁即 OK。

---

## 4. 蜂鸣器

```bash
cd tests/buzzer_beep && idf.py set-target esp32s3 && idf.py build flash monitor
```

控制脚 **GPIO15**（有源蜂鸣器 VCC→3V3，GND→GND）。

---

## 5. 4G

```bash
cd tests/lte_at && idf.py set-target esp32s3 && idf.py build flash monitor
```

引脚：**TX=16 RX=17 EN=4**。  
模组 **VBAT 单独供电**（优先电池），与 ESP **共地**。  
串口应看到 `AT` → `OK`；无回包则查供电/TX·RX/EN。

---

## 新增模块测试

复制任一子目录改名 → 改 `project(...)` → 改 `main/app_main.c` → 引脚用 `common/board_pins.h`。
