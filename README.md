# Ridership — 双阵列 ToF 双向客流计数器

吸顶安装的门禁/通道客流统计：双 VL53L5CX 主路径双向计数，灰度相机作多人嫌疑辅助；本地 OLED / 蜂鸣；经 **BLE / Wi‑Fi MQTT / 4G MQTT** 上报同一套 JSON。仓库含可编译固件、轻量网页控制台、单模块测试工程与方案文档。

主分支：`ridership`。

## 功能

- **双向计数**：虚拟门线；日累计进 / 出；在场 `occ = max(0, in − out)`
- **本地交互**：OLED 计数与状态；超员 / 低电蜂鸣；按键清零与网络模式切换
- **近场配网**：BLE（广播名 `PC-xxxxxx`）写 Wi‑Fi、下发命令、Notify 实时数据
- **远程看数**：Wi‑Fi 与 4G（Air780E）MQTT
- **低功耗**：无人超时待机；近距或按键唤醒
- **网页演示**：单页静态控制台（BLE + Wi‑Fi MQTT + 4G MQTT），无原生 App

## 硬件

| 模块 | 型号 |
|------|------|
| 主控 | ESP32-S3-WROOM-1-N8R8 |
| ToF | VL53L5CX ×2（8×8，XSHUT 改址） |
| 相机 | GC0308（触发式灰度） |
| 显示 | 0.96″ SSD1306 OLED |
| 4G | Air780E |
| 电源 | ETA6003 + 3.3 V Buck-Boost + 约 3000 mAh |

外壳见 `mechanical/`。引脚定义：`main/include/board_pins.h`。

## 仓库结构

```
main/                 主固件（任务 / 驱动 / 算法 / 网络 / 电源 / UI）
components/vl53l5cx/  ST VL53L5CX ULD 移植
web/                  网页控制台
tests/                单模块工程（ToF / OLED / 相机 / 4G / 按键等）
docs/                 技术方案、软件方案、验收手册、采购清单
mechanical/           外壳打印说明
partitions.csv        自定义分区（容纳 ULD）
```

## 编译烧录

- ESP-IDF **v5.1+**（推荐 5.2 / 5.3），目标 `esp32s3`
- 本板 ToF 占用 GPIO43/44，串口监视请用 **USB-Serial/JTAG**

```bash
git clone https://github.com/fuskoi/Self-play.git
cd Self-play
git checkout ridership

idf.py set-target esp32s3
idf.py build
idf.py -p COMx flash monitor
```

监视器输入 `help` 查看调试命令。完整用例见 `docs/验收测试手册.md`。

## 网页控制台

```bash
cd web && npx --yes serve -p 8080
# http://localhost:8080/
```

场外演示请托管到 HTTPS（如 Netlify 拖入 `web/`）。详见 [`web/README.md`](web/README.md)。

| 通道 | 要点 |
|------|------|
| BLE | Chrome 或 iOS Bluefy；GATT `0xFFF0`（含空场标定） |
| Wi‑Fi MQTT | 遥测 `device/pcounter-<后缀>/telemetry`，命令 `…/cmd` |
| 4G MQTT | 遥测 `ridership/telemetry`，命令 `ridership/cmd` |

三端控制一致：清零、空场标定、刷新、超员阈值、网络模式；遥测字段 `cal` 表示标定状态。写 Wi‑Fi 密码仅 BLE。

## 架构

```
双 ToF → 分簇 / 跟踪 / 过线 →（可选）相机人数提示
              ↓
     日计数 · 告警 · 待机
              ↓
     telemetry ── BLE / Wi‑Fi MQTT / 4G MQTT
```

细节：

- [`docs/嘉立创星火计划-ToF客流计数器-软件技术方案.md`](docs/嘉立创星火计划-ToF客流计数器-软件技术方案.md)
- [`docs/嘉立创星火计划-ToF客流计数器-技术方案.md`](docs/嘉立创星火计划-ToF客流计数器-技术方案.md)

## 文档

| 路径 | 内容 |
|------|------|
| `docs/验收测试手册.md` | 功能与准确率验收步骤 |
| `docs/tof-fov-coverage.html` | ToF 顶装视场覆盖示意（浏览器打开） |
| `docs/…软件技术方案.md` | 软件架构与协议 |
| `docs/…技术方案.md` | 系统与硬件方案 |
| `docs/…采购清单.md` | BOM |
| `tests/README.md` | 单模块工程 |
| `web/README.md` | 网页部署 |
| `mechanical/打印说明.md` | 外壳 |

## 许可与贡献

固件依赖 ESP-IDF 与 ST VL53L5CX ULD，请遵守各自上游许可。欢迎 Issue / PR。商用请自行评估公网 MQTT、证书与隐私合规。
