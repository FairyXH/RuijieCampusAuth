# HXXY-WiFi STA 重连守护（wwan-watchdog）

> 2026-11-27。R3G 实测。对应 `openwrt/files/etc/wwan-watchdog.sh`、
> `openwrt/files/etc/init.d/wwan-watchdog`、`openwrt/files/etc/config/wwan-watchdog`。

## 1. 现象

路由器 2.4G 上的 STA（`wireless.wwan`，SSID `HXXY-WiFi`，PEAP +
EAP-MSCHAPv2）无法保持在线。表现为两种形态交替：

- 关联后 PEAP 在方法协商后被立刻拒绝：
  `CTRL-EVENT-EAP-FAILURE` → `deauthenticated Reason: 23=IEEE8021X_FAILED`；
- 关联后服务器完全不回 PEAP Start，客户端等满 60 秒：
  `Authentication with <bssid> timed out`。

两种失败都会让 wpa_supplicant 把网络块标记为
`CTRL-EVENT-SSID-TEMP-DISABLED`，并把当前 BSSID 加入 ignore list
（10s → 60s → 120s 递增）。短暂恢复后，只要再失败一次又回到同样状态。

## 2. 结论

- **不是路由器配置错误，也不是账号密码错误。** 2026-11-26 23:18:43 同一份
  配置、同一账号完成过 PEAP 并拿到 DHCP `10.80.1.102`，mwan3 判定 online，
  ping 223.5.5.5 成功。
- **失败发生在校园网侧。** 00:05:58 AP 主动 `Reason: 3=DEAUTH_LEAVING`
  踢掉 STA；00:06 起 PEAP 连续被拒。同一时刻手动触发有线 EAP-MD5，
  守护进程报 `未找到认证服务器`（交换机根本不应答 EAPOL-Start），
  有线 WAN 也 ping 不通网关。也就是说凌晨链路/认证服务本身就时断时续，
  无线只能靠反复重试抢窗口。
- **有线与无线的夜间策略不同。** 有线守护按 `quiet_start=0` /
  `quiet_end=360` 在 00:00–06:00 暂停；无线不遵守该窗口，必须整夜重试。
  这是本文件对应实现的核心前提。

## 3. 旧 watchdog 的问题

路由器上原有一个手写的 `/etc/wwan-watchdog.sh`（2026-11-23）：

- 只判断 `iw dev ... link`，关联但 EAP 未完成也算“在线”；
- 固定 10 秒一轮，且收到 `EAP-FAILURE` 后仍然调用 `reconnect`，
  此时网络块是 `TEMP-DISABLED`，`reconnect` 是空操作；
- 不区分“链路断开”和“认证被拒”，也不清 BSSID ignore list；
- 只存在于设备 overlay，不在仓库里，重刷镜像即丢失。

## 4. 新实现

`wwan-watchdog.sh` 是 3 秒 tick 的状态机，无限重试，永不放弃。

| 状态 | 行为 |
|---|---|
| `COMPLETED` | 健康；若 30s 没有 IPv4，调 `ubus call network.interface.wwan up` |
| `DISCONNECTED`/`SCANNING`/`INACTIVE` | 每个 tick 执行一次 `poke` |
| `ASSOCIATING`/`ASSOCIATED`/`AUTHENTICATING`/`4WAY_HANDSHAKE`/`GROUP_HANDSHAKE` | 只在握手中；超过 `stall_reset` 才强制重来，避免自己打断正常握手 |
| 控制 socket 消失 | 先 `ubus up`，再不行 `wifi up <device>`；30s 冷却 |

`poke` 的三步是本实现的关键：

```sh
wpa_cli disable_network "$id"   # 单独 enable_network 清不掉 TEMP-DISABLED
wpa_cli enable_network  "$id"   # 与 disable 成对后才把 disabled=2 打回 0
wpa_cli bssid_ignore clear      # 清掉失败后累积的 BSSID ignore list
wpa_cli reconnect
```

实测：`enable_network` 单独调用返回 OK 但标记仍是 `[TEMP-DISABLED]`；
`disable` + `enable` + `reconnect` 后 1 秒内出现新的
`SME: Trying to authenticate`（00:25:08、00:28:16 两次验证）。

## 5. 配置

`/etc/config/wwan-watchdog`：

| 选项 | 默认 | 说明 |
|---|---|---|
| `enabled` | 1 | 总开关 |
| `iface` / `device` / `network` | 空 | 留空自动识别第一个 `mode='sta'` 接口 |
| `interval` | 3 | tick 间隔（秒） |
| `quiet_interval` | 60 | `ruijie-auth` 处于静默窗口时的重试间隔 |
| `ip_grace` | 30 | 关联成功但无 IPv4 多久后拉起 DHCP |
| `stall_reset` | 6 | 握手中超过多久强制重来 |
| `socket_recover_cooldown` | 30 | 控制 socket 消失后的重建冷却 |

服务由 procd 托管（`START=97`，`respawn 3600 5 5`）。镜像构建在
`scripts/build-image.sh` 里补 `S97wwan-watchdog` 链接；ipk 构建在
`scripts/build-ipk.sh` 里安装三个文件，并把 `/etc/config/wwan-watchdog`
写进 conffiles。

## 6. 实机验证（2026-11-27 00:28–00:31）

- 00:28:13 PEAP 超时失败 → `TEMP-DISABLED`；
- 00:28:16 守护进程清标记、清 ignore list、重新关联；
- 00:28:54 起稳定在约 7–9 秒一次完整尝试（3s tick + 扫描/关联开销），
  持续无限循环；
- 日志已节流：`stuck` 与 `retry` 都只在第 1 次和每 20 次时打印；
- `S97wwan-watchdog` 链接存在，重启后自启动。

## 7. 已知限制

1. 服务器完全不回 PEAP Start 时，wpa_supplicant 内部仍有约 60 秒 EAP
   超时；`stall_reset=6` 会在超时前强制新关联，代价是同一时刻只保留
   一条进行中的握手。
2. 高频重试意味着每小时数百次 EAP。若校园 AC/RADIUS 对失败次数做
   MAC 级限流或黑名单，可能反而延长不可用时间；需要时把 `interval`
   调大（例如 10）即可。
3. STA 每次成功关联都会占用本账号的一个无线会话名额（1 有线 + 2 无线
   政策）。这是账号共享场景下的固有成本，不是本守护引入的。
4. 静默窗口内改为 `quiet_interval`（默认 60 秒）重试，而不是完全停手：
   同一窗口里校园 WLAN 也拒绝 PEAP，3 秒节奏只会让 netifd 每 6 秒把
   `wwan` 接口上下一次、并发出一条 mwan3 hotplug 事件。2026-11-29
   实测：窗口内降到 60 秒后，`Interface 'wwan' is now down` 不再增长，
   load average 从 2.12 落到 0.64。窗口结束时守护进程按 `interval`
   立刻恢复密集重试。把 `quiet_interval` 调成与 `interval` 相同即可
   退回旧行为。
