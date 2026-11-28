# USB Wi-Fi 网卡槽位自动绑定（20-usb-wifi-slot）

> 2026-11-27。R3G + Bridgesil USB3.2 扩展坞 + MediaTek MT7921AU（`0e8d:7961`）。

## 1. 现象

扩展坞上的 USB 无线网卡插好后，`radio4` 的 AP 能正常起来；但只要重新插拔
（或换一个扩展坞口），AP 就静默消失：

- `iw dev` 里没有 `phyN-ap0`
- `ubus call network.wireless status` 里 `radio4` 是
  `up: false, retry_setup_failed: true`
- 驱动本身完全正常：`lsusb -t` 显示 `Driver=mt7921u, 5000M`，
  固件 `WM ____010000 Build 20231109190959` 正常加载

同时每次重插，`/etc/config/wireless` 里都会**多出一个** `radioN`：

```
config wifi-device 'radioN'
	option path 'platform/1e1c0000.xhci/usb2/2-1/2-1.<port>/2-1.<port>:1.0'
	option band '6g'
	option disabled '1'
```

## 2. 根因

`wifi-device` 节是用**物理路径**索引 phy 的。扩展坞的端口路径会变：

| 事件 | 路径 | phy |
|---|---|---|
| 直插路由器本体 | `usb2/2-1` | phy2 → 18:39 拔掉 |
| 扩展坞 2 号口 | `usb2/2-1/2-1.2` | phy4 |
| 扩展坞 3 号口 | `usb2/2-1/2-1.3` | phy5 → phy7 → phy8 → phy9 |

路径一变，`radio4` 里钉死的 `path` 就再也匹配不上任何 phy，netifd 找不到
设备，AP 直接消失，而且**不报错、不重试**。

多出来的 `radioN` 来自两处自动配置：

1. `/etc/hotplug.d/ieee80211/10-wifi-detect`
   → 任何新 phy `add` 都无条件跑一次 `/sbin/wifi config`
2. `/etc/hotplug.d/net/91-usb-wifi`
   → USB 无线 netdev 出现时再跑一次 `wifi config` + **全量 `wifi reload`**

`wifi config` 会为「没有对应节的 phy」补一个默认节：`band=6g`（CN 下 6GHz
全部 disabled，永远起不来）、`disabled=1`。于是每换一次口，配置里就多一个
死节，越积越多。

## 3. 实现

`openwrt/files/etc/hotplug.d/ieee80211/20-usb-wifi-slot`，监听 phy 级
hotplug（比 netdev 更早，此时 `DEVPATH` 已指向 `.../2-1.3/2-1.3:1.0/ieee80211/phyN`）：

1. 只处理 `DEVPATH` 含 `/usb` 且 `idVendor/idProduct` 为 `0e8d:7961` 的 phy
2. 从 `DEVPATH` 剥离出 UCI 路径，写进 `wireless.radio4.path`
3. 扫掉所有指向「已不存在的 USB phy」的 `wifi-device`（连同其 `wifi-iface`），
   板载 PCI 路径的 radio0/radio1 不受影响
4. 后台等 phy 可用 → `ubus call network reload` → `wifi up radio4`，
   最多重试 3 次，成功/失败都写 `usb-wifi` 日志

同时 `91-usb-wifi` 增加 VID/PID 判断，遇到这块卡直接退出，避免它再跑一次
`wifi config` + 全量 `wifi reload` 和槽位迁移打架。

`10-wifi-detect` 保持原样：它补出的临时死节会被 `20-usb-wifi-slot` 在第 3 步
删掉，不修改发行版自带文件。

## 4. 验证（2026-11-27 22:43）

用 `rmmod mt7921u` + `modprobe` 完整模拟重新插拔（等价于固件重新加载）：

```
phys after rmmod: phy0 phy1
modprobe → phy9
usb-wifi: radio4 up on phy9 (2-1.3)
phy#9  phy9-ap0  ssid Openwrt  channel 149 (5745 MHz), width 80 MHz, center1 5775
```

另做过一次故障注入：故意把 `radio4.path` 写成不存在的 `2-1.9`，并造一个
指向 `2-1.8` 的 `radio9`，手动触发 `ACTION=add` 后：

```
usb-wifi: radio4 path: '.../2-1.9/2-1.9:1.0' -> '.../2-1.3/2-1.3:1.0'
usb-wifi: removed stale section radio9
```

## 5. 信道：为什么 `channel 149` 有时落到 153

MT7921 固件在 80MHz 块内**不尊重边缘主信道**。实测矩阵（`center1` 始终 5775）：

| 请求 | 实际 |
|---|---|
| 149 | **153** |
| 153 | 153 |
| 157 | 157 |
| 161 | **157** |

即「向外侧请求会被吸附到内侧相邻信道」。40MHz 同样（请求 149 → center 5755、
主信道 153）；**20MHz 不受影响**（`HE20` + 149 → 主信道 149、center 5745）

关键补充：**模块加载后的首次 `set_channel` 会尊重请求值**。真实插拔等于重新
加载固件，因此拿到的是 149；之后的 `wifi down/up` 重配才会漂到 153。这也解释了
为什么同配置有时读 149、有时读 153。

如果需要「任何时刻重启都必须是 149」，只能退到 `HT20/HE20`。

## 6. `txpower 3.00 dBm` 是假象

`iw dev` / `iwinfo` 报 3 dBm 是 mt7921 不回写 mac80211 `wdev` 字段的老问题。
真实功率看 debugfs：

```
/sys/kernel/debug/ieee80211/phyN/user_power         -> 23      (UCI txpower 生效)
/sys/kernel/debug/ieee80211/phyN/mt76/txpower_sku   -> EEPROM 26–27 dBm (HE/VHT80)
```

`option txpower '23'` 是有效的，`user_power=23` 即证据；只是显示值不动。

## 7. 已知限制

1. 槽位名写死 `radio4`、VID/PID 写死 `0e8d:7961`。换别的 USB 网卡需要改常量。
2. 如果卡被插到**另一个 hub**（路径前缀不是 `usb2/2-1`），路径照样会更新，
   但 `91-usb-wifi` 会对它走通用分支（因为 VID/PID 匹配仍会跳过，实际不会）。
3. 卡完全拔掉时 `radio4` 以 `disabled=1` 停用，hostapd 里不再保留幽灵
   BSS；插回时由 `20-usb-wifi-slot` 自动改回 `disabled=0` 并拉起。
4. `10-wifi-detect` 补出的临时死节有极短窗口存在，随后被删除。

## 8. 拔卡后必须停用槽位（幽灵 BSS 与 beacon 风暴）

只把 `radio4.path` 留着不管，拔卡后 netifd 仍把 `radio4` 报成
`up: true`，hostapd 里留下一个已经没有 phy 的 BSS：

```
ubus list | grep hostapd
hostapd.phy10-ap0      # 在用的板载 5G AP
hostapd.phy9-ap0       # 早已消失的 MT7921U
logread: hostapd: Failed to set beacon parameters   # 每 6 秒一次
```

内核里已经没有对应 phy，`ip link` 也没有 netdev，但 hostapd 每次重设
beacon 都失败。后果不是 AP 挂掉（`phy10-ap0` 上的客户端照常转发），
而是**系统日志被刷爆**：16KB 的 logread 环形缓冲区只剩约 8 分钟历史，
排查其他问题时什么都看不到。

处理方式：`uci set wireless.radio4.disabled='1'` + `wifi down radio4`，
BSS 立刻消失、报错停止。`20-usb-wifi-slot` 负责反向操作（插卡时把
`disabled` 改回 `0` 并提交），所以停用不影响下次插卡。注意**不能**用
`wifi reload` 代替 `wifi down radio4`：后者只拆这一个 radio，前者会把
在用的 5G AP 也重建一次。
