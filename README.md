# WT32-ETH01 极客运维双模固件 (`v3.2.1-geekops`)

基于 [martin-ger/esp32_eth_wifi_bridge](https://github.com/martin-ger/esp32_eth_wifi_bridge) (`v3.1.0`, ESP-IDF `v5.5.4`) 深度定制，专为**安防监控工地调试**与 **极客运维 (GeekOps)** 配套打造的 WT32-ETH01 双模固件。

## 核心特性

### 1. 模式 A（默认）：L2 透明网桥 + 冷门段单向延迟兜底 DHCP
- **纯二层透明透传**：Wi-Fi AP 与 RJ45 有线口处于同一广播域，完整兼容海康 SADP、大华私有协议、天视通 UDP/3001、雄迈 DVRIP、ONVIF 及跨网段 ARP 发现。
- **单向延迟兜底 DHCP（手机永远保持自动 DHCP）**：
  - **有线口零泄露**：兜底 DHCP 仅从 Wi-Fi 侧发出，绝不向 RJ45 网口发送 `DHCPOFFER`/`DHCPACK`，零风险污染客户内网或触发交换机 DHCP Snooping 封口。
  - **有真 DHCP 自动透传**：现场有路由器时自动拿真实网段 IP 与真实网关。
  - **无 DHCP 防冲突兜底**：孤立 PoE 交换机或纯静态监控网下，1.6 秒无上游 DHCP 响应即自动仅向 Wi-Fi 侧下发冷门私网 `10.254.254.253/24`（租约 1800s / 支持 RFC 2131 无缝续租、**无 Option 3 假网关**），**永不与现场 `192.168.x.x` 设备撞 IP**；网桥自身同步启用 `http://10.254.254.254`，插拔换网或真 DHCP 出现自动退回透传。
- **有线口真实广播/环路统计接口 (`GET /api/field`)**：实时输出有线口 `bcast_pps`、`mcast_pps`、`arp_pps`、`rx_pps`、`top_mac`、物理口速率/双工及 DHCP 模式。
- **低抖动无线优化**：默认强制关闭 Wi-Fi 省电（`WIFI_PS_NONE`）。

### 2. 模式 B：手机热点外网共享 (`STA → ETH NAT`)
- **给离线 NVR/摄像头临时喂网**：在 `/config` → **Field Ops & Dual Mode (GeekOps)** 填一次手机热点名称与密码，即可在首页 `/` **一键切换模式 A/B**。
- **首页直显有线设备 IP**：WT32 连上手机热点后通过 RJ45（`192.168.50.1/24`）共享 4G/5G 网络并广播真实 DNS，首页直接列出所有有线口已分配的设备 IP 与 MAC。
- **30 秒防失联自动回退**：开机 30 秒内连不上手机热点自动切回模式 A 重启，永不失联。
- **注意**：模式 B 仅用于直连单台 NVR/摄像头或孤立交换机，**切勿插入已有路由器的客户办公网**。

## 刷机与升级（直接去 Releases 下载）

1. **全新 WT32-ETH01 完整刷机（推荐）**：
   - 下载 `wt32-eth01-geekops-full-0x0.bin`（已合并 bootloader + 分区表 + ota_data + 主程序）。
   - 使用乐鑫官方 Flash Download Tool 或 `esptool.py` 从地址 **`0x0`** 一次烧录即可：
     ```bash
     esptool.py --chip esp32 --baud 460800 write_flash 0x0 wt32-eth01-geekops-full-0x0.bin
     ```
2. **已有旧版网页 OTA 升级**：
   - 下载 `wt32-eth01-geekops-ota.bin`，进 WT32 网页 `/config` → **Firmware Update (OTA)** 上传即可（已开启回滚保护，且将回滚确认延后至 Wi-Fi 与网页服务拉起之后）。

## 致谢与协议

- 上游项目：[martin-ger/esp32_eth_wifi_bridge](https://github.com/martin-ger/esp32_eth_wifi_bridge)
- 开源协议：遵循原仓库 MIT License。
