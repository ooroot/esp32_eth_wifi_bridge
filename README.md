# WT32-ETH01 极客运维双模固件 (`v3.1.0-geekops`)

基于 [martin-ger/esp32_eth_wifi_bridge](https://github.com/martin-ger/esp32_eth_wifi_bridge) (`v3.1.0`, ESP-IDF `v5.5.4`) 深度定制，专为**安防监控工地调试**与 **极客运维 (GeekOps)** 配套打造的 WT32-ETH01 双模固件。

## 核心特性

### 1. 模式 A（默认）：L2 透明网桥 + 单向延迟兜底 DHCP
- **纯二层透明透传**：Wi-Fi AP 与 RJ45 有线口处于同一广播域，无 NAT 隔阂，完整兼容海康 SADP、大华私有协议、天视通 UDP/3001、雄迈 DVRIP、ONVIF 及跨网段 ARP 发现。
- **单向延迟兜底 DHCP（手机永远保持自动 DHCP）**：
  - **有线口零泄露**：兜底 DHCP 仅从 Wi-Fi 射频侧发出，绝不向 RJ45 网口发送 `DHCPOFFER`/`DHCPACK`，彻底杜绝污染客户内网或触发网管交换机 DHCP Snooping 封口。
  - **有真 DHCP 自动透传**：手机连上热点后先将 `DHCPDISCOVER` 透传至有线口，现场有路由器时自动拿真实网段 IP 与真实网关。
  - **无 DHCP 秒连兜底**：在孤立 PoE 交换机或纯静态监控专网中，若 1.6 秒内有线侧无上游 DHCP 响应，WT32 自动仅向 Wi-Fi 侧下发 `192.168.1.253/24`（短租约 120 秒、**不下发 Option 3 假网关**），避免手机卡在“正在获取 IP”或导致环路检测/局域网体检误报。
  - **无路由器也可进后台**：隔离网络下网桥自身 4 秒后自动启用管理 IP `http://192.168.1.254`（无假网关）；拔插换网线或检测到上游真 DHCP 时自动退回 DHCP 客户端模式。
- **有线口真实广播/环路统计接口 (`GET /api/field`)**：
  直接从 RJ45 有线侧统计每秒纯广播 (`bcast_pps`)、组播 (`mcast_pps`)、ARP (`arp_pps`)、总收包 (`rx_pps`)、最高频广播源 MAC (`top_mac` / `top_pps`)、物理口速率/双工及当前 DHCP 状态，供极客运维读取有线侧真实环路与风暴指标。
- **低抖动无线优化**：默认强制关闭 Wi-Fi 省电（`WIFI_PS_NONE`），显著降低无线侧延迟抖动。

### 2. 模式 B：手机热点外网共享 (`STA → ETH NAT`)
- **给离线设备临时喂网**：用于新工地无宽带或隔离监控专网下，给 NVR/摄像头临时连接外网做萤石/乐橙云绑定、扫码解绑、对时或固件升级。
- **使用方式**：进入网页后台 `/config` → **Field Ops & Dual Mode (GeekOps)**，填写手机热点名称与密码，将 **Work Mode** 切换为 `Hotspot Share (Phone -> ETH)` 并点击 **Save & Reboot**。
- **有线侧自动分配**：WT32 连上手机热点后开启 lwIP NAPT，通过 RJ45 口（`192.168.50.1/24`，地址池 `192.168.50.10–100`）向直连设备共享手机 4G/5G 网络。
- **30 秒防失联自动回退**：开机后若 30 秒内未连上手机热点（例如换工地忘开热点），WT32 会自动将模式重置回**模式 A（L2 网桥）**并重启放出调试热点，永不失联。
- **注意**：模式 B 会在 RJ45 口开启 DHCP 与网关，仅用于直连单台 NVR/摄像头或孤立交换机，**切勿插入已有路由器的客户办公网**。

## `/api/field` 返回示例

```json
{
  "ver": "3.1.0-geekops",
  "mode": "bridge",
  "eth_up": true,
  "eth_speed": 100,
  "eth_duplex": "full",
  "dhcp_mode": "upstream",
  "fallback_active": false,
  "ip": "192.168.123.88",
  "bcast_pps": 2,
  "mcast_pps": 5,
  "arp_pps": 1,
  "rx_pps": 42,
  "top_mac": "00:12:41:AA:BB:CC",
  "top_pps": 1,
  "sta_count": 1,
  "uptime": 123
}
```

## 云端编译与网页 OTA 升级

本仓库已内置 GitHub Actions 工作流（`.github/workflows/build-ota.yml`），基于官方 `espressif/idf:v5.5.4` 镜像自动编译，无需本地安装 ESP-IDF：

1. 推送代码到 `master` 分支，或在 **Actions** 页面手动触发 `Build WT32-ETH01 OTA Firmware (GeekOps Dual-Mode)`。
2. 编译完成后，在运行记录底部 **Artifacts** 下载 `wt32-eth01-geekops-ota-firmware.zip`，解压得到 `wt32-eth01-geekops-ota.bin`。
3. 打开 WT32 网页后台 `/config` → **Device Management → Firmware Update (OTA)**，上传 `wt32-eth01-geekops-ota.bin` 即可完成升级（已启用 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`，异常自动回滚）。

## 致谢与协议

- 上游项目：[martin-ger/esp32_eth_wifi_bridge](https://github.com/martin-ger/esp32_eth_wifi_bridge)
- 开源协议：遵循原仓库 MIT License。
