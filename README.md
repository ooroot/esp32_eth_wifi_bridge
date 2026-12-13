# WT32-ETH01 极客运维双模口袋网桥固件 (`v3.3.1-geekops`)

基于 [martin-ger/esp32_eth_wifi_bridge](https://github.com/martin-ger/esp32_eth_wifi_bridge)（`v3.1.0`, ESP-IDF `v5.5.4`）深度定制，专为**安防监控 / 弱电现场调试**打造的 WT32-ETH01（ESP32 + LAN8720）双模固件。

> **独立可用，也可与极客运维 App 深度联动**：不装任何 App 时，直接用手机浏览器或 `tcpdump`/Wireshark 即可使用全部网桥、被动嗅探、双模式切换与远程抓包功能；搭配 **极客运维 (GeekOps) Android** 时可自动免 Root 接管二层环路检测、私接 DHCP 侦测、ARP 冲突排查、LLDP/CDP 识别与抓包。

---

## 核心特性

### 1. 模式 A（默认）：L2 透明网桥 + 单向延迟兜底 DHCP
- **纯二层透明透传**：Wi-Fi AP 与 RJ45 有线口处于同一广播域，完整兼容海康 SADP、大华私有协议、天视通 UDP/3001、雄迈 DVRIP、ONVIF 与跨网段 ARP 发现。
- **单向延迟兜底 DHCP（手机永远保持自动获取 IP）**：
  - **有线口零泄露**：兜底 DHCP 仅从 Wi-Fi 侧发出，绝不向 RJ45 网口发送 `DHCPOFFER`/`DHCPACK`，零风险污染客户内网或触发交换机 DHCP Snooping 封口。
  - **有真 DHCP 自动透传**：插入带路由器的现场网络时，手机与盒子直接拿到上级路由真实 IP 与网关。
  - **孤网防冲突兜底**：插入无 DHCP 的孤立 PoE 交换机或纯静态监控网时，仅向 Wi-Fi 侧下发冷门私网 `10.254.254.x`（手机 `.253`，网桥 `.254`，**无 Option 3 假网关**），永不与 `192.168.x.x` 监控设备撞 IP。
  - **插拔网线自动重拿 IP**：在「孤网兜底 ↔ 上级 DHCP」网段切换时自动轻踢已连手机，1～2 秒内自动重连拿到新网段 IP，免手动开关 Wi-Fi。
- **零发包被动嗅探与风暴防抖告警**：
  - 插上网线即零发包被动发现活跃内网私网段（仅统计 RFC1918 私网，自动过滤外网回包）、802.1Q / QinQ VLAN 标签、交换机 LLDP/CDP 邻居。
  - 实时统计有线口 `rx_pps` / `bcast_pps` / `arp_pps` / `mcast_pps` 及 Top 广播源 MAC，风暴告警采用 **3 秒连续防抖**，避免 1 秒 `/24` ARP 扫描误报。
- **低抖动优化**：强制关闭 Wi-Fi 省电（`WIFI_PS_NONE`），内置 `CST-8` 时区。

### 2. 模式 B：手机热点外网共享 (`STA → ETH NAT`)
- **给离线 NVR / 摄像头临时喂网**：在 `/config` 填一次手机热点 SSID 与密码，即可在网页首页 `/` 或极客运维 App 中**一键切换模式 A / B**。
- **有线端即插即上网**：通过 RJ45（`192.168.50.1/24` + 真实 DNS）共享手机 4G/5G 网络，首页直显已连有线设备的 IP 与 MAC。
- **30 秒防失联回退**：开机 30 秒连不上预设热点自动切回模式 A 重启，永不失联。
- **注意**：模式 B 仅用于直连单台 NVR/摄像头或孤立交换机，**切勿插入已有路由器的客户办公网**。

### 3. 紧凑双语网页后台 + TCP `:19000` 远程抓包
- **移动端优先紧凑双语 UI**：自动识别浏览器中/英文并支持顶部一键切换，手机端免缩放即可完成全部状态查看与配置。
- **按需远程抓包 (`TCP :19000`)**：连接后输出标准 `0xa1b2c3d4` PCAP 二进制流，固件层自动过滤 TCP `19000` 自身流量防止 Wi-Fi 自激环路。
  ```bash
  # Termux / Linux / macOS 直接实时看包
  nc 10.254.254.254 19000 | tcpdump -nn -r -
  ```

### 4. 极客运维 (GeekOps) 免 Root 盒子侧诊断接口
所有探测直接在 WT32 有线口（`eth0`）发包与采样，手机端无需 Root 即可直达物理二层：

| 接口 / 端口 | 协议 | 用途 |
| :--- | :--- | :--- |
| `UDP :19001` | 广播信标 | 收到 `WT32_DISCOVER` 立即回 `WT32_GEEKOPS`，任意 DHCP 路由下 50ms 秒发现 |
| `GET /api/field` | HTTP JSON | 有线口速率/双工、DHCP 模式、广播/ARP/组播 pps、风暴告警、私网段、VLAN、LLDP/CDP |
| `GET /api/probe/loop?ms=1000` | HTTP JSON | 有线口发二层回环探测帧，返回回环回显次数、广播速率与 Top 发包源 MAC/IP |
| `GET /api/probe/dhcp?ms=2500` | HTTP JSON | 有线口原生广播 DHCP DISCOVER，识别现场全部 DHCP 服务器（私接野路由侦测） |
| `GET /api/probe/arp?ip=<IP>` | HTTP JSON | 有线口原生 ARP WHO-HAS，捕获同 IP 多个应答 MAC（IP 冲突检测） |
| `GET /api/box/mode?mode=l2\|nat` | HTTP JSON | 远程一键切换模式 A（`l2`）或模式 B（`nat`）并自动重启生效 |
| `TCP :19000` | Raw PCAP | 实时有线口二层抓包流（供 App 抓包、LLDP/CDP 侦听及 Wireshark/tcpdump 使用） |

---

## 刷机与升级（前往 Releases 下载）

1. **全新 WT32-ETH01 完整刷机（推荐）**：
   - 下载 `wt32-eth01-geekops-full-0x0.bin`（已合并 `bootloader` + `partition-table` + `ota_data` + 主程序）。
   - 使用乐鑫 Flash Download Tool 或 `esptool.py` 从偏移地址 **`0x0`** 一次写入：
     ```bash
     esptool.py --chip esp32 --baud 460800 write_flash 0x0 wt32-eth01-geekops-full-0x0.bin
     ```
2. **已有旧版网页 OTA 升级**：
   - 下载 `wt32-eth01-geekops-ota.bin`，进网页后台 `http://10.254.254.254/config` → **Firmware Update (OTA)** 上传升级即可（已启用回滚保护，确认时机延后至 Wi-Fi 与网页服务启动之后）。

## 致谢与协议

- 上游项目：[martin-ger/esp32_eth_wifi_bridge](https://github.com/martin-ger/esp32_eth_wifi_bridge)
- 开源协议：遵循原仓库 MIT License。
