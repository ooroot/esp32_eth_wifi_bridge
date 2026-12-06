# WT32-ETH01 极客运维双模固件（v3.1.0-geekops）云端编译与 OTA 指南

本源码包基于 `martin-ger/esp32_eth_wifi_bridge` (v3.1.0) 改造，内置：
1. **模式 A（默认 · L2 透明网桥）**：
   - **单向延迟兜底 DHCP**：有线口零发包泄露（绝不污染客户网络/不触发交换机封口）；现场有真 DHCP 自动透传，无 DHCP 1.6 秒后仅向 Wi-Fi 手机下发 `192.168.1.253/24`（**无假网关 Option 3**、短租约 120s），网桥自身切到 `192.168.1.254` 方便打开网页；换网线或真 DHCP 出现自动退回透传。
   - **有线侧广播/风暴 JSON 接口**：`GET /api/field` 返回有线口真实 `bcast_pps`、`mcast_pps`、`arp_pps`、`top_mac`、网口速率/双工、当前 DHCP 状态。
   - **关闭 Wi-Fi 省电（`WIFI_PS_NONE`）**：降低无线延迟抖动。
2. **模式 B（手机热点共享 · STA → ETH NAT）**：
   - 在 WT32 网页 `/config` → `Field Ops & Dual Mode (GeekOps)` 中填一次手机热点名称与密码，切为 `Hotspot Share (Phone -> ETH)` 并保存重启。
   - WT32 连上手机热点后，通过 RJ45 网口（`192.168.50.1/24`）把手机 4G/5G 流量共享给直连的 NVR/摄像头/交换机。
   - **30 秒防失联保险**：如果开机 30 秒内连不上手机热点，自动切回模式 A 重启并放出 `esp32-bridge` 热点。

## 零环境 GitHub Actions 云端编译（3 分钟拿到 OTA `.bin`）
1. 在 GitHub 上 Fork `https://github.com/martin-ger/esp32_eth_wifi_bridge`（或新建一个仓库）。
2. 将本压缩包解压后的文件覆盖上传/推送到你的仓库 `master` 分支（确保包含 `.github/workflows/build-ota.yml`）。
3. 打开仓库顶部的 **Actions** 标签页，等待 `Build WT32-ETH01 OTA Firmware (GeekOps Dual-Mode)` 跑完（约 2～3 分钟，全程使用官方 `espressif/idf:v5.5.4` 镜像）。
4. 点进运行记录，在底部 **Artifacts** 下载 `wt32-eth01-geekops-ota-firmware.zip`，解压出 `wt32-eth01-geekops-ota.bin`。
5. 手机连接 WT32 网页后台（`/config` → `Firmware Update (OTA)`），直接上传 `wt32-eth01-geekops-ota.bin` 即可完成升级（原厂已开启 OTA 自动回滚保护，刷坏自动回退）。
