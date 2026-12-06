# 定制固件配件清单（R3G 全功能版 → R4A 裁剪版）

> 文档性质：定制件的能力边界与体积账。不是包清单，是"功能件"清单。
> 基线：`MiR3G_V1_Openwrt` 0.11.5 全功能镜像（2026-11-26）。
> 体积口径：`镜像` 列为该件在 squashfs 中的占用（实测 `xz -9` 或 IPK `Size`），
> `安装` 列为运行时解包后的占用（影响 overlay）。
> 生成日期：2026-12-04。

---

## 一、基线镜像（2026-12-07）

两档共享同一套源码与基线，差异只在包集与重型件。

| 项 | R3G 完整版 **0.15.5** | R4A 精简版 **0.13.11** |
|---|---|---|
| 目标 | `ramips/mt7621` / `xiaomi_mi-router-3g` | `ramips/mt7621` / `xiaomi_mi-router-4a-gigabit` |
| 基线 | OpenWrt 24.10.8，内核 6.6.144，backports 6.12.96 | 同 |
| 包数 | 516（kmod 254） | 241（kmod 69） |
| sysupgrade | 55,420,026 B | 10,355,810 B |
| 分区 | 128 MiB NAND（UBI：rootfs + rootfs_data 同卷） | 16 MiB NOR，`IMAGE_SIZE` 15,204,352 B |
| sysupgrade SHA256 | `a900d63412fe5f8150775ace2243230d1bc0a8aa3e672aaee148bf5d46afbe0f` | `b6865628e1b04a94e6f3a07a28112692d83fb84d10edf864f82dce8faebf164e` |
| 无线 | MT7602(2.4G) + MT7612(5G)，解锁 cfg80211 6.6.144 | MT7603(2.4G) + MT7612(5G)，同源解锁模块 |
| 形态 | 仅 sysupgrade（Breed 分割镜像停在 0.14.0） | 仅 sysupgrade |

> 两档都不内置任何学校配置、账号、个人端点或单机脚本；见 5.0 红线。

---

## 二、定制配件（A–G）

编号与裁剪决策一一对应。**"R3G/R4A"列 = 该件是否在对应镜像内**；
"默认"列出厂状态，不是能力上限。版本取自两份 `*.manifest`。

> LuCI 前端与 zh-cn 词条随守护进程 ipk 一起打包时（A10、C1），manifest
> 只出现守护进程包名，G 列按镜像内实际文件核对。

### A. 认证核心

| # | 配件 | 实现 | R3G | R4A | 默认 |
|---|---|---|---|---|---|
| A1 | 锐捷 802.1X 认证（EAP-MD5 / PEAPv0-MSCHAPv2） | `ruijie-auth` **0.15.0-c2**（C，静态 970KB） | ✓ | ✓ | `enabled=1`，空账号池待机不发包 |
| A2 | 569B 私有尾（CRC16/XMODEM、位反转取反、MD5 链式凭据、0x17–0x7E 属性集） | 同上 | ✓ | ✓ | 启用 |
| A3 | 服务器私有属性 5 段解析（GBK 消息、0x6F 布局、版本门、15B 解混淆、TLV） | 同上 | ✓ | ✓ | 启用 |
| A4 | 账号池（≤5）+ 轮换 | 同上 | ✓ | ✓ | 关闭（只有 1 账号） |
| A5 | 认证服务器学习/锁定 + 探测缓存 | 同上 | ✓ | ✓ | 启用 |
| A6 | 时间段限制（`quiet_window`） | 同上 | ✓ | ✓ | **关闭**（0 = 不限制） |
| A7 | 家庭网络暂停 | 同上 | ✓ | ✓ | 启用（`pause_on_home`） |
| A8 | WAN 自动识别 / 多选 / MAC 修改 | 同上 | ✓ | ✓ | `device=auto` |
| A9 | 外网探测（DNS + TCP 53，可配 HTTP 二次确认） | 同上 | ✓ | ✓ | 启用；目标运行时取自 DHCP DNS |
| A10 | LuCI 8 页全中文 + 日志轮转 + unix socket 控制 | `luci-app-ruijie-auth` + zh-cn | ✓ | ✓ | 启用 |
| A11 | CLI（status/status --json/auth/logoff/pause/resume/reload/accounts/servers/discovery/mac/interfaces/profile/tail/selftest/version/daemon） | 同上 | ✓ | ✓ | — |

### B. 防检测

| # | 配件 | 实现 | R3G | R4A | 默认 |
|---|---|---|---|---|---|
| B1 | UA2F（内核改 HTTP UA / TLS SNI） | `ua2f` 4.10.2 + 自写 LuCI | — | ✓ | 停用 |
| B2 | UA3F（NFQUEUE 改 TCP timestamp / window） | `ua3f` 3.7.0 | ✓ | — | 停用 |
| B3 | nftables 伪装：IPv4 TTL=128、TCP MSS=1460、IPID=0 | `ruijie-disguise` | ✓ | ✓ | **`off`**（`basic`/`full` 需手动开） |
| B4 | DoH | `https-dns-proxy` 2026.05.06 + LuCI + zh-cn | ✓ | ✓ | **不带上游**；无实例、`force_dns=0` |
| B5 | dnsmasq 强制 DoH / 禁 AAAA / 禁负缓存 / 禁 rebind | `zz-common-defaults`、`fw-autodetect` | ✓ | ✓ | 仅 DoH 启用后接管；AAAA 按实际 IPv6 决定 |
| B6 | UA3F 作用域限定（只拦校园上行） | `ua3f-scope` + cron(1min) | ✓ | — | 随 UA3F |
| B7 | sysctl 伪装（TTL=128、关 timestamps/ECN） | `90-ruijie.conf` | ✓ | ✓ | 仅校园模式启用时下发 |

### C. 链路与上行

| # | 配件 | 实现 | R3G | R4A | 默认 |
|---|---|---|---|---|---|
| C1 | 链路保活（限速哑流量，他机一用即让行） | `netalive` **0.5.0-c2**（C，112KB）+ LuCI 3 页 + zh-cn | ✓ | ✓ | **关闭** |
| C2 | 多上行故障切换（ICMP 探测、切换清 conntrack） | `mwan3` 2.11.16 + LuCI + zh-cn | ✓ | ✓ | 单上行时禁用，>1 才启用 |
| C3 | USB 共享 WAN（RNDIS/NCM/ECM/ipheth → `usbwan`） | `90-ruijie-usbwan` + usbnet 驱动 | ✓ | 镜像含，无 USB 口 | 热插拔 |
| C4 | STA 上行保活 | **已移出固件**（部署专用，由设备本地维护） | — | — | — |
| C5 | 断网自动重启（6h 无 ping） | `watchcat` 1-r17 + LuCI + zh-cn | ✓ | ✓ | 启用，目标由探测填充 |

> C2 的成员按实际逻辑接口生成，顺序由 metric 决定，不写死接口名。
> C3 在 R4A 无 USB 硬件，脚本存在但不会触发。

### D. QoS 与统计

| # | 配件 | 实现 | R3G | R4A | 默认 |
|---|---|---|---|---|---|
| D1 | 按主机公平分配 + CAKE（锚 br-lan，`dual-dsthost`/`dual-srchost`） | `sqm-scripts` 1.6.0 + `tc-tiny` + `kmod-sched-cake` + `kmod-ifb` + LuCI | ✓ | ✓ | **禁用**，按协商速率预填 95% |
| D2 | 整形容量随上行自动调整 | `fw-autodetect` 下发 + `sqm-uplink-sync` + cron(2min，R3G) | ✓ | ✓（仅 autodetect） | 随 D1 |
| D3 | 按设备流量统计（1h 持久化） | `nlbwmon` 2024.02.21 + LuCI + zh-cn | ✓ | ✓ | 启用 |
| D4 | 按接口流量统计（5min 持久化、PNG） | `vnstat2` + `vnstati2` + LuCI + zh-cn | ✓ | — | 启用 |

> 两档均用 `tc-tiny`（不是 `tc-full`）；SQM 只需要 `tc` 虚拟包的提供者。

### E. 服务与工具

| # | 配件 | 实现 | R3G | R4A | 默认 |
|---|---|---|---|---|---|
| E1 | OpenClash + mihomo softfloat + GeoSite | `luci-app-openclash` 0.48.002 + mihomo 1.19.34 | ✓ | — | 停止 |
| E2 | ZeroTier | **不内置**（厂商中心服务，见插件红线）；需要时装 ipk | — | — | — |
| E3 | frpc 内网穿透（可指向任意 frps） | `frpc` 0.51.3 + LuCI + zh-cn | ✓ | — | 停止 |
| E4 | UPnP（nftables 后端、LAN 侧 secure mode） | `miniupnpd-nftables` 2.3.9 + LuCI + zh-cn | ✓ | ✓ | 启用 |
| E5 | 网络唤醒 | `luci-app-wol` + zh-cn + `etherwake` | ✓ | ✓ | 可用 |
| E6 | 命令面板 | `luci-app-commands` + zh-cn | ✓ | — | 可用 |
| E7 | 打印服务器 | `p910nd` + `luci-app-p910nd` + `kmod-usb-printer` + hotplug | ✓ | — | 热插拔 |
| E8 | USB/IP（导出 ADB/串口/存储） | `usbip` + `usbip-server` + `usbip-client` + `usbip-share` | ✓ | — | 监听 3240 |
| E9 | OpenVPN（可指向任意服务端/自建） | `openvpn-mbedtls` 2.6.23 | ✓ | ✓ | 关闭 |
| E10 | OpenGNB（去中心化，可自建 index） | `opengnb` 1.6.9 + LuCI + zh-cn | ✓ | ✓ | 关闭 |
| E11 | N2N（可自建 supernode） | `n2n` 3.1.1 + LuCI + zh-cn | ✓ | ✓ | 关闭 |

### F. USB 能力（R4A 无 USB 口）

| # | 配件 | 实现 | R3G | R4A |
|---|---|---|---|---|
| F1 | 存储自动挂载（vfat/exfat/NTFS3/ext4/f2fs/Btrfs/XFS） | `20-usb-mount` + `block-mount` + 文件系统工具 | ✓ | 镜像含，无口 |
| F2 | USB 无线网卡自动注册为 radio | `91-usb-wifi` + `20-usb-wifi-slot` + 固件包 | ✓ | 镜像含，无口 |
| F3 | USB 网卡 / 手机共享 WAN | 见 C3 | ✓ | 无口 |
| F4 | USB/IP、打印共享 | 见 E7/E8 | ✓ | — |

### G. 界面与系统

| # | 配件 | 实现 | R3G | R4A | 默认 |
|---|---|---|---|---|---|
| G1 | Vantage 主题 + 实时仪表盘 + 中文 | `luci-theme-vantage` 1.0.21 + `luci-app-vantage` + zh-cn | ✓ | ✓ | 启用 |
| G2 | LuCI 全量 + 中文 + SSL + compat | `luci-ssl`、`luci-i18n-*`、`luci-compat` | ✓ | ✓ | 启用 |
| G3 | 首启统一下发默认值 | `zz-common-defaults`（+ `zz-r3g-defaults` 完整版专属） | ✓ | ✓ | 一次性 |
| G4 | LuCI 静态资源缓存击穿 | `99-luci-cache-bust` | ✓ | ✓ | 一次性 |
| G5 | 手动装包恢复（`/etc/custom-packages` + U 盘） | `custom-packages-restore` + `keep.d` + `99-custom-packages` | ✓ | ✓ | 一次性 |
| G6 | sysupgrade 保留规则 | `keep.d/`（plugin-data、custom-packages、openclash、natfrp） | ✓ | ✓ | — |
| G7 | SQM/vnstat/openclash 自愈 | `r3g-defaults` init + `zz-r3g-defaults` | ✓ | — | 一次性 |
| G8 | 无线频段解锁（全信道、DFS 不等 CAC、功率不压 EIRP） | 补丁版 `cfg80211.ko` 6.6.144（md5 `05a8b5e9…`，构建叠加层 `openwrt/kmods/`） | ✓ | ✓ | 启用 |
| G9 | 定时任务 | `crontabs/root`（ua3f-scope 1min、sqm-uplink-sync 2min） | ✓ | — | — |

## 三、基础层（非定制，但构成镜像）

| 层 | 内容 | 说明 |
|---|---|---|
| 无线 | `wpad-mbedtls`、`wireless-regdb`、`hostapd-common`、`iw`、`iwinfo` | mbedtls 版 wpad 同时提供 AP+STA |
| 内核模块 | 254 个（USB 全功能、板载、插件依赖、打印） | 清单 `scripts/kmods-r3g.txt` |
| USB 固件 | 15 个（ath9k-htc、carl9170、rt2800-usb、rtl8xxxu 系列、mt7601u、r8152、brcmfmac-usb、rs9113、edgeport） | 仅 F2 使用 |
| 文件系统 | ntfs-3g、dosfstools、e2fsprogs、f2fs-tools、f2fsck、btrfs-progs、mkf2fs | 仅 F1 使用 |
| 基础工具 | `bash`、`curl`、`unzip`、`ethtool`、`pciutils`、`httping`、`etherwake`、`ip-full`、`ipset`、`usbutils`、`usb-modeswitch` | mwan3/诊断/UPnP 依赖 |
| Ruby | `ruby` + 8 个子包 | 由 OpenClash 依赖链带入 |
| 镜像工具 | `mtd`、`ubi-utils`、`fwtool`、`usign` | sysupgrade 与恢复 |

---

## 四、复核结果（2026-12-07）

对 0.15.5 / 0.13.11 做的文档↔镜像一致性复核，逐项解包两份 rootfs 与
manifest 比对，发现并修正了三处偏差：

| 偏差 | 实际情况 | 修正 |
|---|---|---|
| G8 声称两档"启用"解锁，md5 `1185483e…` | 24.10.8 镜像自 0.14.0 起一直装的是官方 `cfg80211.ko`（393,300 B，`fe653c20…`），解锁只以独立 ipk 存在 | 构建脚本加入 `openwrt/kmods/6.6.144/cfg80211.ko` 叠加层；0.15.5/0.13.11 rootfs 实测 `05a8b5e9…`（391,956 B） |
| E6 两档均标 ✓ | R4A 精简层没有 `luci-app-commands`（menu=0，视图 0） | R4A 改为 "—（精简层未含）" |
| A10/C1 的 LuCI 在 manifest 中"消失" | `luci-app-ruijie-auth`、`luci-app-netalive` 及 zh-cn 打包在守护进程 ipk 内，不单列 | 在 §二 增加打包方式说明，避免按包名误判 |

其余 A–G 项、5.0 红线、两份工具包 README 均已与 0.15.5 / 0.13.11 的
实测数据一致；`sha256sum -c checksums.txt` 分别为 52/52 与 45/45 通过。

---
## 五、硬编码审计（2026-12-04）

原则：**任何部署环境的假设都不得写死。要么留空由首次探测填入，要么不启用依赖它的服务。**
R3G 与 R4A 同时适用。

### 5.0 固件通用性红线（2026-12-07）

> 与 `docs/FIRMWARE_PLUGIN_POLICY.md` 并列的第二条红线：那份管"哪些插件
> 能进固件"，本节管"哪些配置和脚本能进固件"。

**通用固件里不得出现任何只对某一台设备、某一个学校、某一条线路成立的
内容。** 这类内容属于部署定制，只能落在设备运行时，不得写进
`openwrt/files/**`、`openwrt/scripts/**`，也不得打进随镜像分发的 ipk。

判定口径：把它装到另一台同型号路由器、换一条上行，它是否立刻变成错误
或攻击面。是，则属于部署专用。

| 类别 | 禁止进固件（本项目实际出现过） |
|---|---|
| 学校/单位标识 | 学校代码、服务名、静态 ID、`profile_name`、校名 |
| 账号与凭据 | 学号、密码、token、证书、ZeroTier 节点密钥 |
| 网络身份 | 特定 SSID/BSSID/MAC、固定 IP/网段/网关 |
| 个人服务端点 | 个人化 DoH 地址、个人 FRP 隧道、私人域名 |
| 单机脚本 | 只服务某台上行/某块网卡的守护脚本 |
| 单机调参 | 针对某条线路的限速值、某个时段的静默窗口 |

允许进固件的是**机制**而不是**取值**：探测脚本、profile 导入流程、LuCI
页面、空默认值。取值由首启探测或用户在设备上填写。

**两条落地规则**

1. **设备专用改动只改设备。** 长期保留就写进设备的 `/etc/*.sh`、
   `/etc/config/*`，用 `/lib/upgrade/keep.d/` 或 `sysupgrade.conf` 保住；
   不要顺手改仓库源码——那会随下一次构建扩散到所有设备。
2. **镜像默认值必须是中性空值。** 认证器 `enabled` 可以默认开（空账号池
   时待机不发包），但设备、学校、账号、上游 DNS 必须为空或 `auto`。

**构建前静态检查（命中即阻断）**

```sh
grep -rniE "HXXY|华厦|school_code|profile_name|S12016004" openwrt/files openwrt/scripts
grep -rnE "\b(10|172|192)\.[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}\b" openwrt/files
grep -rnE "([0-9a-f]{2}:){5}[0-9a-f]{2}" openwrt/files
grep -rniE "resolver_url|frp-ice|natfrp|zerotier" openwrt/files openwrt/scripts
```

**构建后核 rootfs 与 manifest**

```sh
grep -c wwan-watchdog <manifest>          # 应为 0
ls <root-ramips>/etc/wwan-watchdog.sh     # 应不存在
```

**缓存陷阱**：镜像构建会复用 `build/ipk-c/*.ipk`。改过 ipk 内容后必须先
删除缓存 ipk 再编，否则旧包会被烘进 rootfs——2026-12-07 曾因此把已移除
的 watchdog 带进一版镜像。

**已清理项（2026-12-07，commit `03eee2a`）**

| 移除项 | 归属 |
|---|---|
| `wwan-watchdog`（脚本 + init + config） | 设备专用：STA 上行保活，改由该设备本地维护 |
| `https-dns-proxy` 的 `resolver_url` | 个人化 DoH 端点 |
| `zzz-zt-zone` | 被禁插件的 glue；`build-target.sh` 现直接拒绝 `zerotier` |
| 认证器学校字段 | 默认配置只留 `auth_mode` / `device=auto`，学校走 profile |

清理后的镜像：R3G `0.15.3`（sha256 `3fd9a78d…`）、R4A `0.13.8`
（sha256 `e82a3b9b…`），manifest 中 `wwan-watchdog` 计数为 0。

### 5.1 必须去掉的写死项

| # | 位置 | 写死内容 | 问题 | 改为 |
|---|---|---|---|---|
| H1 | `zz-common-defaults` / `zz-r3g-defaults` | `ruijie-auth.main.device='wan'` | 包默认本来是 `auto`（认证器自带 WAN 自动识别），被首启脚本覆盖回单网口假设 | 保留 `auto`；探测脚本只补候选列表，不改 device |
| H2 | `zz-common-defaults` | 探测 domain/url = baidu，fallbacks = bing/qq | 探测目标绑定中国站点 | 留空；只做 DNS + TCP 两层，HTTP 二次确认改为可配置、默认空 |
| H3 | `/etc/config/ruijie-auth` | `connectivity_targets` = 223.5.5.5 等 4 个 CN DNS | 同上 | 留空；运行时取 WAN 的 DHCP DNS，取不到才用通用公共集 |
| H4 | `zz-common-defaults` / `zz-r3g-defaults` | 静默窗口 0–360 默认开启 | 某校时间表，不是通用行为 | 默认 `quiet_window=0`；由学校档案 `quiet_start/end` 驱动 |
| H5 | `zz-common-defaults` | DoH bootstrap `119.29.29.29,223.5.5.5`、resolver `doh.pub` | 绑定单一地区 DNS 服务商 | 留空；首启探测候选 DoH，成功才写入 |
| H6 | `zz-common-defaults` | `dhcp.filter_aaaa='1'` | IPv6 可用网络会被误伤 | 默认 0；仅检测到 WAN 无 IPv6 时开启 |
| H7 | `zz-r3g-defaults` / `mwan3` | 成员 `wan/usbwan/wwan` + metric 2/1/3 + `wan.metric=20` | R3G 的 USB 拓扑 | 首启按实际逻辑接口生成成员；不存在的不建 |
| H8 | `zz-r3g-defaults` | mwan3 `track_ip` = 223.5.5.5 / 119.29.29.29 | CN 公共 DNS | 优先用该接口网关；网关不可 ping 时降级为链路状态 |
| H9 | `sqm` + `sqm_uplinks` + `zz-r3g-defaults` | 85/55、95/95、三组 uplink 容量；且 section 名 `lan` 与 `wan` 互相冲突 | 速率是链路假设；两套配置矛盾 | 单一 section（锚 br-lan）；速率首启按链路协商速率探测，探测不到**不启用**整形 |
| H10 | `watchcat` | `pinghosts` = 223.5.5.5 / 119.29.29.29 | CN 公共 DNS | 用默认网关；网关不可达时用通用回退 |
| H11 | `90-ruijie.conf` | 全局禁用 IPv6 | 环境假设，且与 H6 重叠 | 默认不写；改为可选开关 |
| H12 | `zz-r3g-defaults` | `sqm.wan.*` 设 95000 并 `disable` 服务 | 与 `/etc/config/sqm` 的 br-lan 方案冲突，**R3G 上 SQM 实际从未生效** | 统一为一套：br-lan + 探测速率 + 明确的 enabled 策略 |

### 5.2 保留的常量（协议或行为参数，与环境无关）

- `ruijie-disguise`：TTL=128、MSS=1460、IPID=0 —— 这是伪装目标值本身
- `flow_offloading=0` —— nft 改写的技术前提
- `uhttpd` 监听 `0.0.0.0` —— 启动时序修复
- `nlbwmon` 目录与 1h 提交、`usbipd` 3240、`p910nd` 9100 —— 标准端口/路径

（`wwan-watchdog` 的 3s/60s/30s/6s 曾列在此处，2026-12-07 起该脚本整体
移出固件，见 5.0。）

### 5.3 已符合的

- `/etc/config/ruijie-auth` 的 `device 'auto'`（H1 是首启脚本把它改坏的）
- 认证器自身实现 WAN 多选与自动识别

### 5.4 自动探测脚本设计（`zz-autodetect`）

只做五件事，探测失败一律留空、不启服务：

1. **等 WAN 拿到地址**（最多 30 s，取默认路由）
2. **上行识别**：默认路由 → `ubus call network.interface dump` → 逻辑接口名 → 写 mwan3 成员（有几个写几个）
3. **链路速率**：`/sys/class/net/<dev>/speed`；Wi-Fi/未知则留空，SQM 保持禁用
4. **DNS/DoH**：先取 DHCP 下发的 DNS；DoH 候选逐个 3 s 探测，成功才写
5. **写标记** `/etc/.autodetect-done`，只在首次或接口集合变化时重跑

### 5.5 ZeroTier 手动安装的前提（R4A）

| 项 | 事实 |
|---|---|
| `/dev/net/tun` | **R4A 当前不存在**；需先装 `kmod-tun`（26,506 B） |
| 包 | `zerotier 1.14.1-r3`，ipk 501,233 B，安装 1,064,960 B |
| 依赖 | `kmod-tun`、`ip`、`libminiupnpc`、`libnatpmp1`、`libatomic1`、`libstdcpp6` |
| 空间 | overlay 7.6 MiB，装完约剩 6 MiB |
| 身份 | `/var/lib/zerotier-one` 在 tmpfs，**sysupgrade 会丢节点 ID**；如需保留，加 `/lib/upgrade/keep.d/zerotier` |
| feed | 镜像已配 24.10.0 官方源，`opkg update && opkg install zerotier kmod-tun` 即可 |

R3G 镜像已含 `kmod-tun`，无需额外准备。

# 附录 A：R3G 全量配件状态

| 分类 | 件 | R3G |
|---|---|---|
| A | A1–A11 认证全栈 | 全有（UA3F 档） |
| B | B1 UA2F | 无（R3G 走 B2） |
| B | B2 UA3F | 有，`full` |
| B | B3–B7 | 全有 |
| C | C1 netalive | **无（0.11.5 未编入）** |
| C | C2–C5 | 全有 |
| D | D1–D4 | 全有 |
| E | E1–E8 | 全有 |
| F | F1–F4 | 全有 |
| G | G1–G9 | 全有 |

---

# 附录 B：R4A 裁剪决策

决策来源：用户 2026-12-04 指定。

| 分类 | 决定 | 具体 |
|---|---|---|
| A | 全留 | A1–A11 |
| B | 砍 B2 | 保留 B1（UA2F）、B3、B4、B5、B6、B7；**删除 UA3F 与 ua3f-scope** |
| C | 留 C1、C2、C4、C6 | 保留 netalive、mwan3、STA 看门狗、watchcat；砍 C3（USB 共享 WAN） |
| D | 留 D1–D3 | 砍 D4 vnstat（1.05 MB，与 D3 功能重叠）；`tc` 选 `tc-tiny` |
| E | 留 E4、E5 | 保留 UPnP、WoL；砍 E1 OpenClash、E2 ZeroTier、E3 frpc、E6 commands、E7 打印、E8 USB/IP |
| F | 全砍 | F1–F4（无 USB 口） |
| G | 砍 G5 | 保留 G1–G4、G6–G9；删除 `custom-packages` 恢复链 |

### 编号勘误

原始清单 C 段只有 C1–C5（C5 = watchcat）。指定的"C6"在清单中不存在，
按 **watchcat（原 C5）** 处理。若 C6 另有所指，需更正。

---

# 附录 C：R4A 体积账

基线 10,880,098 B；上限 15,204,352 B（14,848 KiB）。

| 增量项 | 类型 | 体积 |
|---|---|---:|
| C1 netalive 0.4.4（Go，squashfs） | 新增 | +1,840,000 |
| C2 mwan3 + LuCI + i18n + iptables 栈 | 新增 | +165,000 |
| C6 watchcat + LuCI + i18n | 新增 | +11,000 |
| D1 SQM（sqm-scripts/tc-tiny/cake/ifb/sched-core） | 新增 | +217,000 |
| D3 nlbwmon + LuCI + chartjs | 新增 | +45,000 |
| ~~D4 vnstat~~ | 砍 | 0 |
| E4 UPnP + 依赖库 | 新增 | +120,000 |
| E5 WoL + etherwake | 新增 | +11,000 |
| G1 Vantage 四包 | 新增 | +150,000 |
| G8 解锁 cfg80211 | 替换 | ±0 |
| A/B/G 其余 | 已在 lite 或纯脚本 | 0 |
| **增量合计** | | **≈2,676,000** |
| **预计镜像** | | **≈13,556,000** |
| **余量** | | **≈1,648,000（12.1%）** |

风险：这是用 IPK `Size`（gzip）估算 squashfs（xz）增长，误差约 ±15%。
最终数字必须由一次真实构建确认。

可回旋空间：

| 措施 | 省出 | 余量变为 |
|---|---:|---:|
| 砍 D4 vnstat（已采纳） | 1,050,000 | ≈12.1% |
| `tc-full` → `tc-tiny`（已采纳） | 24,000（实测，不是 130 KB） | +0.02 MB |
| netalive 转 C 后 | ≈1,700,000 | ≈20% |
| 认证器转 C 后 | ≈1,500,000 | ≈30% |

结论：**按当前选择余量 12.1%，可以装；两条 C 版落地后余量过 30%，空间不再是指标。**
D4 已砍，`tc-tiny` 已采纳（与 R3G 一致）。

---

# 附录 D：决策状态与待确认

已确定（2026-12-04）：

| 项 | 结论 |
|---|---|
| D4 vnstat | 砍 |
| `tc` 变体 | `tc-tiny`（与 R3G 一致） |
| G8 无线解锁 | R4A 与 R3G 均全开 |
| 硬编码 | 全部按 §5.1 去除，R3G 同步改造 |
| ZeroTier | 不预装，保留手动安装能力 |
| netalive | 编入 R3G 与 R4A |

仍待确认：

1. C6 是否即 watchcat（原 C5）——当前按 watchcat 处理。
2. `zz-autodetect` 是否与本次 R4A 构建同期落地，还是先出 R4A 再回改 R3G。
3. ZeroTier 的 `/lib/upgrade/keep.d/zerotier` 是否预置（预置后升级保留节点 ID）。
4. H4 静默窗口默认关闭——是否影响现有校园部署的即用性（需要学校档案补齐时间表）。

---

# 附录 E：实施状态（2026-12-04）

## E.1 新增

| 文件 | 作用 |
|---|---|
| `openwrt/files/usr/sbin/fw-autodetect` | 拓扑探测：主上行、探测目标、IPv6、SQM 预填、mwan3 成员、watchdog 目标 |
| `openwrt/files/boards/common/etc/uci-defaults/zzz-autodetect` | 首启调用探测（排序最后） |
| `openwrt/files/etc/hotplug.d/iface/05-autodetect` | 上行 up/down 后补跑探测（5s 去抖） |
| `openwrt/luci-app-ua2f/` | UA2F 的 LuCI 页 + ACL + 菜单 + 中文词条 |
| `openwrt/scripts/build-ipk-ua2f.sh` | 打 `all` 架构的 UA2F 前端 ipk |

## E.2 改造

| 文件 | 变化 |
|---|---|
| `files/boards/common/etc/uci-defaults/zz-common-defaults` | 去全部环境假设；校园功能默认关；探测目标/DNS/速率不写 |
| `files/boards/xiaomi_mi-router-3g/etc/uci-defaults/zz-r3g-defaults` | 只保留整机专属项；删除 mwan3/SQM/IPv6 的写死；增加 ZeroTier keep.d |
| `files/etc/config/ruijie-auth` | `enabled=0`、`disguise=off`、静默窗口关、探测目标清空 |
| `files/etc/config/sqm` | 单段 `lan` 锚 br-lan；速率留空；`enabled=0` |
| `files/etc/config/sqm_uplinks` | 清空，只留示例 |
| `files/etc/config/mwan3` | 只留 globals + default_rule；成员由探测生成 |
| `files/etc/config/watchcat` | `pinghosts` 留空，由探测填 |
| `files/etc/sysctl.d/90-ruijie.conf` | 去掉 IPv6 全局禁用 |
| `files/etc/init.d/ruijie-disguise` | 模式 off 时不改 sysctl；basic/full 时应用并在 stop 时还原 |
| `files/etc/hotplug.d/iface/90-ruijie-auth` | 不再写死 wan/usbwan，任意上行事件触发 reload |
| `scripts/build-target.sh` | 包清单过滤注释；UA2F LuCI；`THEME=vantage` 开关；探测脚本入 overlay |
| `scripts/build-image.sh` | 复制 `boards/common`；加入 netalive；权限修正 |
| `scripts/packages/lite.txt` / `standard.txt` | 加入 mwan3 / SQM(tc-tiny) / nlbwmon / UPnP / WoL / watchcat |
| `scripts/profiles/xiaomi_mi-router-4a-gigabit{,-v2}.env` | `THEME=vantage` |

## E.3 版本

本次构建版本号 `0.12.0`，用于与 0.11.5 区分。

## E.4 构建结果（2026-12-04，Ubuntu VM / IB 24.10.0）

| 项 | R3G 完整版 | R4A 精简版 |
|---|---:|---:|
| 包数 | 512 | 233 |
| sysupgrade | 59,413,626 | 11,535,458 |
| 上限 | —（128MiB NAND） | 15,204,352（余量 24%） |
| kernel1 | 3,181,020（与 0.11.5 逐字节一致） | 同左 |
| Breed 合并镜像 | 67,371,008 | —（Breed 单刷 sysupgrade） |
| 解锁 cfg80211 | md5 `8838d292…`（与 0.11.5 相同模块） | 同左 |
| blockdfschan 剥离 | ✅（镜像内 3 处引用） | ✅ |
| netalive | ✅ 0.4.5（镜像内；C 版 ipk 0.5.0-c1 可选升级） | ❌ 镜像未含（C 版 ipk 0.5.0-c1 可直装） |

已同步的工具包目录：

- `D:\Files\Develop\OpenWrt\MiR3G_V1-Openwrt\`：0.12.0 全套（Breed/
  kernel1/rootfs0/sysupgrade/manifest/BUILD_INFO/ruijie-auth ipk），
  0.11.5 移入 `Backup/firmware-2026-12-04/`，checksums.txt 重算，
  README 已更新。
- `D:\Files\Develop\OpenWrt\MiR4A_V1-Openwrt\`：新增 0.12.0 sysupgrade/
  manifest/BUILD_INFO/ruijie-auth ipk/luci-app-ua2f ipk + README.md +
  checksums.txt；旧第三方镜像保留未动。

R4A 部署注意：当前实机为官方 24.10.1（6.6.86），本镜像基于 24.10.0
（6.6.73），OpenWrt 内直刷属降级，需 `sysupgrade -n -F`；Breed 刷入
则无版本问题（见该目录 README）。

## E.5 2026-12-05 重编：R4A 0.12.1

按当前源码（含认证器 C 版差分工具链，未改变固件行为）重出精简档：

| 项 | 值 |
|---|---|
| 版本 | 0.12.1 |
| sysupgrade | 11,535,458 B（与 0.12.0 同尺寸，仅认证器版本号变化） |
| SHA256 | `e8dfcce363750e9d4203995d9d65821e4f45fb96a822b3fd7023950354105946` |
| 包数 | 233 |
| 认证器 | ruijie-auth 0.12.1 |
| 解锁模块 | md5 `8838d292…`（未变） |
| 默认值 | 认证 `enabled=0`、`device=auto`、`disguise=off`、静默窗口 0；SQM 速率空且禁用 |

已同步到 `D:\Files\Develop\OpenWrt\MiR4A_V1-Openwrt\`（0.12.0 产物已替换），
`checksums.txt` 重算。R3G 侧保持 0.12.0，等真实校园环境测试后再改。

## E.6 2026-12-05：R4A 0.13.0（OpenWrt 24.10.8，全量一致 feed）

### 起因

0.12.x 的镜像存在版本混装：kernel/base-files 来自 24.10.0，而 LuCI 来自
dl 缓存里的 2026 索引（`luci-base 26.301`）。为消除该隐患并给设备一条
正常升级路径，改用 **24.10.8 + 干净 IB**，所有包来自同一套 feed。

### 构建要点

| 项 | 值 |
|---|---|
| Image Builder | `openwrt-imagebuilder-24.10.8-ramips-mt7621.Linux-x86_64` |
| SDK | `openwrt-sdk-24.10.8-ramips-mt7621_gcc-13.3.0_musl` |
| 内核 | 6.6.144 |
| mac80211 | backports **6.12.96** |
| 解锁模块 | 4 个补丁干净应用；vermagic `6.6.144 SMP mod_unload MIPS32_R2 32BIT`、`depends=compat`；兜底规则表（2402/2482/40、2474/2494/20、5150/5925/160）已植入；ipk `0846b81c…` |
| 产物 | sysupgrade 12,059,746 B，SHA256 `8ce8f072…`，233 包，余量 20.8% |

### 检查结果

新增 `scripts/check-image.sh`，对 staged rootfs 做 8 类检查，0.13.0 全部通过：

- 99 个 shell 脚本（镜像自带 busybox + qemu）语法 OK
- 36 个 LuCI 菜单/ACL JSON 有效
- 19 个 uci 配置可解析
- 47 个 rc.d 链接无悬空
- 299 个 ELF 的动态库依赖全部满足
- 68 条 LuCI 菜单视图存在（Vantage 的 dashboard 由 `depends.fs` 自保护）
- ua2f / ruijie-auth 中文词条在位
- 无预设 root 密码（出厂默认，刷后需自行设置）

### 交付

- 工具包更新：`MiR4A_V1_Openwrt_0.13.0_*`、`…_ruijie-auth_0.13.0.ipk`、
  `…_kmod-cfg80211_6.6.144.ipk`；0.12.1 移入 `Backup/firmware-0.12.1/`
- 配置备份：`Backup/cfg-2026-12-05/`（`sysupgrade -b` 归档 + UCI 导出 +
  无线原文）
- 从设备当前 24.10.1 刷 0.13.0 属于升级，`sysupgrade` 不需要 `-F`

### 24.10.8 解锁模块重建手册（下次升版照此做）

1. 下载 IB + SDK + `openwrt-24.10.8.tar.gz`（源码包在 codeload，镜像站无）
2. SDK 解压后若缺 `host/`：`mkdir -p host`（空目录未被 tar 保留）
3. `cp -a <src>/package/kernel/mac80211 sdk/package/kernel/`
4. 把 `source-patches/wireless-unlock/35*.patch` 放进
   `package/kernel/mac80211/patches/subsys/`
5. backports 源码从 `https://sources.openwrt.org/backports-<ver>.tar.zst`
   预置到 `sdk/dl/`（GitHub releases 在境内过慢），校验 `PKG_HASH`
6. `.config` 选 `CONFIG_TARGET_ramips_mt7621_DEVICE_xiaomi_mi-router-4a-gigabit`
   + `CONFIG_PACKAGE_kmod-cfg80211`
7. `make package/kernel/mac80211/compile`；产物
   `bin/targets/ramips/mt7621/packages/kmod-cfg80211_*.ipk`

## E.7 基线统一到 OpenWrt 24.10.8（2026-12-05 决定）

后续所有机型（R4A 精简版、R3G 完整版、其余 lite/standard 档）统一以
**OpenWrt 24.10.8** 为基线，不再回到 24.10.0：

| 项 | 基线值 |
|---|---|
| OpenWrt | 24.10.8 |
| 内核 | 6.6.144 |
| mac80211 / backports | 6.12.96 |
| LuCI（分支当期） | 26.301.70438 |
| 无线解锁模块 | 按 6.6.144 重建，`depends=compat` |
| IB / SDK | `openwrt-imagebuilder-24.10.8-ramips-mt7621`、`openwrt-sdk-24.10.8-ramips-mt7621_gcc-13.3.0_musl` |

原因：24.10.8 是 24.10 分支的当期维护版，所有包来自同一套 feed，消除了
0.12.x 的版本混装；同时设备侧从 24.10.1 刷入属于正常升级。

待办：R3G 完整版按同一基线重编（`VERSION=0.14.0`），复用 E.6 的解锁模块
重建结果——R3G 与 R4A 同属 `ramips/mt7621`，内核相同，模块可直接共用。
R3G 重编后仍需真实校园环境验证。

## E.8 2026-12-06：R4A 0.13.1（内置 ZeroTier + 自写 LuCI）

### 产物

| 项 | 值 |
|---|---|
| 镜像 | `MiR4A_V1_Openwrt_0.13.1_sysupgrade.bin`，12,977,250 B |
| SHA256 | `84e6a68957112721421ad4b474512b915788f3ce8addbb040616985050beb04f` |
| 包数 | 239（0.13.0 为 233） |
| 分区余量 | 12,977,250 / 15,204,352（14.6%） |
| 新增包 | `zerotier 1.14.1-r3`、`kmod-tun 6.6.144-r1`、`luci-app-zerotier 1.0.0`（本仓库） |

### 官方 feed 没有 ZeroTier 的 LuCI

核对 24.10.8 的 `base` / `packages` / `luci` / `routing` / `telephony`
索引：只有守护进程 `zerotier`，没有任何 `luci-app-zerotier`；上游文档也只
给出 UCI 用法。因此前端按 `luci-app-ua2f` 的方式在仓库内自写：

- `openwrt/luci-app-zerotier/`：菜单（服务 → ZeroTier，order 65）、
  ACL（uci `zerotier` + `zerotier-cli`/init 脚本 exec）、JS 视图、
  `zerotier.zh-cn.lmo`
- 视图功能：启停、监听端口、网络段增删（16 位十六进制校验）、
  `allow_managed/global/default/dns`、节点 ID/版本/在线状态与各网络
  状态（`zerotier-cli -j` 只读展示）
- `scripts/build-ipk-zerotier.sh` 打包；`build-target.sh` 在
  `EXTRA_PACKAGES` 含 `zerotier` 时自动构建并加入镜像
- `check-image.sh` 的词条检查加入 `zerotier` 域

### 身份持久化：不要用 keep.d

包内 `/etc/init.d/zerotier` 的行为：

1. 启动时 `rm -rf /var/lib/zerotier-one`
2. 未设 `config_path` 时在该目录重建 `networks.d`，并从 uci 的
   `zerotier.global.secret` 写回 `identity.secret`；secret 为空则用
   `zerotier-idtool generate` 生成后 **`uci commit zerotier`**

因此节点身份实际存在 `/etc/config/zerotier`（conffile，sysupgrade 必保），
`/lib/upgrade/keep.d/zerotier` 指向 tmpfs 没有意义——即使保留，下一次
启动也会被删。0.13.0 及更早的 R3G defaults 里那条 keep.d 规则已删除。
运行状态留在 tmpfs，不产生闪存写入。

首启还会删除包自带的公网 “Earth” 示例网络
（`8056c2e21c000001`），避免只勾“启用”就加入公共网络；只删 section 名为
`earth` 且 ID 仍为示例值的情况，用户自建网络不受影响。

### 同批修掉的两个 bug

- `fw-autodetect`：保留配置升级后若 `sqm.lan` 段不存在，直接 `uci set`
  会 `Invalid argument`；改为先声明段再写值。链路速率是 Mbit，sqm 用
  kbit，改为 `speed * 950`（95%）。
- `build-target.sh`：`make clean` 会删除 Image Builder 的 `dl/`，导致每次
  构建全量重下；本次就因一次镜像站抖动失败 108 个包。改为只清 `tmp/`，
  `dl/` 跨构建保留；失败后预置缓存即可续跑。

### 出厂检查（0.13.1）

| 检查 | 结果 |
|---|---|
| shell 语法（镜像 busybox + qemu） | 101 个，0 失败 |
| LuCI menu/ACL JSON | 38 个，0 无效 |
| uci 配置解析 | 20 个，0 失败 |
| rc.d 链接 | 48 个，0 悬空 |
| ELF NEEDED | 304 个，0 缺失 |
| LuCI 视图 | 69 条，0 缺失 |
| 中文词条 | ua2f / zerotier / ruijie-auth 均在 |
| 解锁模块 | `05a8b5e9…`（6.6.144，镜像内置），与 SDK 产物一致 |

### 刷入与设备验证（2026-12-06，现场 R4A）

- 刷前：`sysupgrade -T` 通过；配置备份
  `Backup/cfg-2026-12-06-pre0131/`；镜像 sha256 在设备上复核一致
- `sysupgrade` 保留配置，重启后 `24.10.8 r29233`，LAN 10.0.0.1、
  SSID `ZXH-WiFi4` / `ZXH`、`sqm.lan`（950000 kbit、enabled=0）均保留
- 首启 `uci-defaults` 正常执行并被清除；`zerotier.earth` 示例网络已删除
- ZeroTier：`zerotier 1.14.1-r3` 运行，`kmod-tun` 已加载、
  `/dev/net/tun` 存在；节点 ID **`162dcb1541`**；加入
  `a581878f7d17481a`（ZhangNet）后先显示 `ACCESS_DENIED`，在
  ZeroTier Central 授权后变为 `OK`，接口 `ztfl6jbr3h`
  **10.90.5.135/24**，5 个直连 peer，本机经该接口 ping 自身 0 丢包；
  `info` 为 `ONLINE`
- 刷 0.13.2 后节点 ID 仍为 `162dcb1541`、地址仍是 `10.90.5.135`，
  证明密钥跟随 `/etc/config/zerotier`（conffile）跨 sysupgrade 保留
- LuCI 页面实测（登录后用浏览器打开）：0.13.1 时菜单在“服务 → ZeroTier”，
  启停/端口/网络段/四个 allow 开关与实时状态均正常，中文词条生效，
  `zerotier-cli -j` 的节点 ID、版本、在线、网络状态都正确渲染
  （0.13.2 起入口改到 **VPN → ZeroTier**，见下）
- 无线：2.4G ch1 20dBm、5G ch149 VHT80 23dBm；`blockdfschan=0`；
  5G 共 28 个信道，`52/100/140` 可用且无 disabled/no-IR
- 稳定观察（8 分钟）：load 0.01，内存可用 21MB，dmesg 仅 MT7621 两条
  PCI BAR 常规告警，logread 无崩溃；nlbwmon 的 netlink 缓冲区提示为
  已知无害项
- 自动探测：`device=wan gateway=192.168.1.1`、`sqm=link 1000Mbit
  prefilled 950000kbit enabled=0`、`mwan3=disabled (single uplink)`、
  `watchcat=targets(192.168.1.1)`

### 已知项（不影响功能）

- `rootfs_data` 是 rootfs 分区尾部剩余空间，不是固定 3MiB。镜像比
  0.13.0 大约 0.9MB，overlay 相应从 3.0MB 降到 2.1MB（可用 1.8MB）。
  ZeroTier 的 `libstdcpp` 占大头；如需更多 overlay 只能减包。
- 0.13.1 镜像里的 `settings.js` 保留了一个 `sectiontitle` 钩子；
  LuCI 的 `form.TypedSection` 固定用 UCI 段名作小标题（此处显示
  `CFGxxxxxx`），该钩子对 TypedSection 无效。仓库源码已删除，0.13.2
  起镜像里不再包含，行为无差异。

### 0.13.2：ZeroTier 菜单移到 VPN（2026-12-06）

- 0.13.1 把入口放在 `admin/services/zerotier`。LuCI 自带顶级
  `admin/vpn`（`luci-base.json`，order 70，`firstchild`，没有子项时
  整个分组不显示），按惯例应放在 VPN 下，用户找不到入口。
- 0.13.2 改为 `admin/vpn/zerotier`，URL
  `/cgi-bin/luci/admin/vpn/zerotier`；VPN 分组因此出现。
- **LuCI 菜单树按登录会话缓存**：只删 `/tmp/luci-indexcache.*`
  不够，改 `menu.d` 后必须注销重登才会刷新。`99-luci-cache-bust`
  只清 indexcache 与静态资源版本，不清会话菜单。
- 镜像 12,977,250 B，SHA256
  `d1ca8a41da11e58443b7e0d7d959fdc5795a91499338c275b63a5c6ad5d1c044`；
  包清单、尺寸与 0.13.1 相同，只有菜单路径和视图源码清理的差异。
- 0.13.1 产物移入工具包 `Backup/firmware-0.13.1/`。

### 站点互访：10.0.0.0/24 ↔ 10.0.1.0/24（2026-12-06）

现象：ZeroTier 显示 ONLINE/OK，但成员连 10.90.5.135 都不通，更看不到
10.0.0.0/24。原因有两层：

1. **防火墙没有 zt zone**。zerotier 包不创建 netifd 接口，`zt*` 设备不
   属于任何 zone，fw4 的 input/forward 链直接丢弃；检查时 nft 规则里
   zt 引用数为 0。
2. 运行中的网络开关被改成了 `allowGlobal=1`、`allowDefault=1`
   （UCI 里 `allow_managed/allow_dns` 还丢了）。这会让控制器一旦下发
   0.0.0.0/0 就顶掉路由器默认路由，属于危险配置。

处理（现场已生效，`/etc/config` 为 conffile，跨升级保留）：

- UCI 恢复 `allow_managed=1`、`allow_global=0`、`allow_default=0`、
  `allow_dns=0`，重启 zerotier 让 init 重写
  `networks.d/<nwid>.local.conf`；`zerotier-cli -j` 复核通过。
- 新增 zone `zt`：`device='zt+'`、input/output/forward 均 ACCEPT、
  不 masquerade；新增 forwarding `lan→zt` 与 `zt→lan`。
  `fw4 reload` 后规则为 `iiface "zt*"` 的 input/forward/output 链，
  `forward_zt` 跳 `accept_to_lan`，`forward_lan` 跳 `accept_to_zt`。
- 源码固化：`files/boards/common/etc/uci-defaults/zzz-zt-zone`，
  仅在 `/etc/config/zerotier` 存在且尚无同名 zone 时创建，幂等。
  `build-target.sh` 与 `build-image.sh` 都会 chmod `etc/uci-defaults/zz*`。

第二段 LAN 的配置与实测（2026-12-06 11:00 左右完成）：

- R3G 其实早已在同一网络：节点 `ecb7b7fc86`、ZT 地址
  `10.90.5.142/24`、状态 `OK`（24.10.0 r28427）。缺的同样是 zone、路由
  和安全的 allow 开关。
- R3G 现场配置：新增 zone `zt`（`device='zt+'`，input/output/forward
  ACCEPT、无 masq）+ `lan↔zt` forwarding；`allow_managed=1 /
  allow_global=0 / allow_default=0 / allow_dns=0` 并重启 zerotier；
  `/etc/rc.local` 增加等待 zt 设备后 `ip route replace 10.0.0.0/24 via
  10.90.5.135` 的启动块（rc.local 在 keep.d 中，跨升级保留）。
- R4A 回程：`/etc/rc.local` 增加 `10.0.1.0/24 via 10.90.5.142`，当前
  路由已生效；zone 已在上一节配置。
- 实测：
  - R4A → `10.0.1.1`：3/3，HTTP 200
  - R3G → `10.0.0.1`：8/8；R3G → R4A 内网终端 `10.0.0.101`：5/5
  - 双方向 RTT 约 400ms：两端的 peer 链接都是 `RELAY`，校园网侧 UDP
    打洞失败，ZeroTier 走中继。功能可用，延迟取决于中继节点。
- 两端都不做 masquerade；若走 ZeroTier Central managed routes 可去掉
  rc.local 里的静态路由，两条路都可用。固件本身不含任何 LAN 网段常量：
  zone 用 `zt+` 设备匹配，路由值属于部署配置。
- `config_path=/etc/zerotier` 的部署：`zz-common-defaults` 现在会在
  该目录存在时写入 `/lib/upgrade/keep.d/zerotier-config`，避免升级后
  init 因配置目录缺失拒绝启动（旧 R3G 靠 luci-app-zerotier 包自带的
  keep 项，0.14.0 起由 defaults 接管）。

## E.9 C 版认证器与保活插件（2026-12-06）

### ruijie-auth C 0.15.0-c1（完成并验收）

- 协议核心 964/964、单元测试 193/0；与 Go 0.13.2 的 `status`
  （文本/JSON）、`log`、`accounts`、`servers`、`discovery`、
  `profile list|show|import`、`selftest`、`--help`、错误路径等输出
  逐字节一致；`profile import` 生成的 UCI 文件与备份命名一致。
- 静态 MIPS32 二进制 969,496 B（strip），ipk 583,194 B，
  sha256 `0233f4359a0f560eb5245f6fed8dce893425cdd79eefce08fc66356efb5645ee`。
- 工具包交付：`MiR4A_V1_Openwrt_ruijie-auth_0.15.0-c1.ipk`。
- R4A 实测（最终二进制放 `/tmp` 直跑，不动 opkg）：`version`、
  `status`、`status --json` 正常，`/proc/net/packet` 无 socket；
  配置与 opkg 状态未变，服务保持 `disabled`。此前子代理的
  安装/卸载测试后已恢复原 Go 二进制（md5 `c2c68542…`）。
- 已知边界：PEAP/EAP-TLS 未做真实认证服务器握手（仅有语料/TLS
  代码审查）；TLS 失败文本来自 mbedTLS 而非 Go；GB18030 仅两字节
  GBK（与现有解码一致）；`version` 的运行时元数据不同。
- 提交：`982ff00`、`70e3051`。

### netalive C 0.5.0-c1（完成并验收）

- 12 个 C 源 + 头文件 + Makefile：UCI 解析、nft 表/mark `0x4e41`/四个
  计数器、2s 采样/6s 窗口/3 次确认、probe（2s 时长 + 6s stall + 并发 4）、
  退避、时间段、status JSON 全部对齐 Go `internal/**`；nft 规则文本与
  Go `accounting/nft.go` 逐行一致。
- 1:1 核对中修正 4 处：probe 线程持有配置深拷贝（对应 Go 的
  `cfg := e.cfg`）；配置重载与时间段外暂停不再 abort repair（Go 只
  abortProbe，repair 结果留到回到 active 再消费）；公共 DNS 先查
  `/etc/hosts`（Go `LookupHost` 的 files-first）；文档块大小 4MiB→1MiB。
- 主机测试两套全过，新增 clone 独立性、hosts 别名/大小写/IPv6 优先用例。
- 交叉产物：MIPS32 rel2、musl、strip 后 112,168 B；ipk 62,060 B，
  sha256 `f757986a8f911962633c49209f3f41d6b052a86a6c08f453011daaffd81b0512`；
  Depends `libc, luci-base, rpcd, firewall4, nftables-json, libcurl4,
  ca-bundle, libgcc1`。
- R4A 实测（生产窗口内，测后完全清理）：下行 keep 50 实测 52.85 Mbps
  （nft self_rx 105.7MB/16s），上行 keep 10 实测 10.56 Mbps；峰值 RSS
  2.8/3.8 MB，MemAvailable 最低 24.0 MB；SIGTERM 后 nft 表删除；
  包/配置/init/LuCI/进程全部还原，无 daemon 触发的 OOM。
- 已知继承行为：Go 引擎把 bit/s 传进 probe 的 `BytesPerSec`（实际按
  字节/秒执行，探测约 2×keep×8），C 版严格保留未修正；jsdelivr CSV
  镜像在 R4A 与构建机均不可达，节点导入管线用本地 CSV 验证。
- 工具包：R4A/R3G 均已放入 `MiR4A_V1_Openwrt_netalive_0.5.0-c1.ipk` /
  `MiR3G_V1_Openwrt_netalive_0.5.0-c1.ipk`；镜像暂不内置，ipk 直装。
- 提交：`dbf9256`、`7944184`、`0f98f14`、`d18c763`。




