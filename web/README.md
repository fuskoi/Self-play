# 轻量手机 / 网页端（交付 D3）

对齐软件方案 **§8**：不做原生 App，**一个静态页**完成近场配网与看数。

| 页 | 路径 | 用途 | 推荐环境 |
|----|------|------|----------|
| **统一控制台** | `index.html` | 三个标签：BLE / Wi‑Fi MQTT / 4G MQTT | 见下 |
| （旧）BLE | `ble-console/index.html` | 跳转到统一页 `?tab=ble` | Chrome / Bluefy |
| （旧）MQTT | `mqtt-board/index.html` | 跳转到统一页 `?tab=wifi` | 任意浏览器 |

统一页标签说明：

- **BLE**：搜 `PC-xxxxxx`、实时计数、写 Wi‑Fi、清零 / 空场标定 / 安装高度 / 门线 / 阈值 / 网络模式 → **Chrome**（Win/Android）或 iOS **Bluefy**
- **Wi‑Fi MQTT** / **4G MQTT**：同样支持清零、空场标定、高度、门线、刷新、阈值、网络模式（发命令 topic）；写路由器密码仍用 BLE

可用 `?tab=wifi` / `?tab=lte` / `?tab=ble` 直接打开对应标签。Broker / topic 会记在浏览器 localStorage。

## 怎么打开

### 交给验收方（公网 HTTPS，推荐）

验收方不在同一局域网时，把静态页托管到公网（**必须 HTTPS**，BLE 才可用）：

1. 打开 [Netlify Drop](https://app.netlify.com/drop)
2. 把本目录整个 `web/` 文件夹拖进去（或只拖 `index.html`）
3. 得到形如 `https://随机名.netlify.app` 的链接，发给验收方即可  
   - 建议登录/认领站点，避免临时站点过期  
   - 深链：`?tab=ble` / `?tab=wifi` / `?tab=lte`

也可 GitHub Pages / Cloudflare Pages / Surge，任意静态 HTTPS 托管均可。

### 本机自测

```bash
cd web
npx --yes serve -p 8080
```

浏览器打开 `http://localhost:8080/`。同 Wi‑Fi 手机访问 `http://电脑IP:8080/` **只能测 MQTT**；手机 BLE 仍需 HTTPS 公网链接。

## 与固件的对应

- BLE 服务 `0xFFF0`：`FFF1` Notify、`FFF2` Wi‑Fi JSON、`FFF3` 命令（含 `calibrate`）、`FFF4` 设备信息  
- 遥测字段 `cal`：`1` 已标定 / `0` 未完成  
- Wi‑Fi MQTT：`device/pcounter-xxxxxx/telemetry` ←→ `…/cmd`  
- 4G MQTT：`ridership/telemetry` ←→ `ridership/cmd`（默认 `broker.emqx.io`）

命令 JSON（三端共用）：`calibrate` / `clear_daily` / `get_status` / `set_install_h` / `set_gate_y` / `set_threshold` / `set_idle_sec` / `set_net_mode`。  
遥测另含 `h` / `gate` / `thr` / `idle`，以及模组位 `tof_a` / `tof_b` / `cam` / `oled` / `ready`（`ready=1` 表示双 ToF+OLED+已标定，可开始计数业务）。网页顶部会显示就绪横幅。MQTT 页在设备通道不匹配时会禁用控制并提示换 Tab。

演示建议：装好量高度 → 下发 → 空场标定 → 微调门线 → MQTT 看数。
