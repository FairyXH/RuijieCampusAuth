# 局域网公平分配与低延迟整形（CAKE on br-lan）

> 2026-11-29。Xiaomi R3G / OpenWrt 24.10.0 / 内核 6.6.73 实测。
> 对应 `openwrt/files/etc/config/sqm`、`openwrt/files/etc/config/sqm_uplinks`、
> `openwrt/files/usr/sbin/sqm-uplink-sync`、
> `openwrt/files/etc/hotplug.d/iface/10-sqm-uplink`、
> `openwrt/files/etc/rc.local`、`openwrt/files/etc/crontabs/root`。

## 1. 需求

- 单台设备下载不得占满链路；多台同时在用时按**在线负载**均分，空闲设备不占份额。
- 满载时延迟对所有人都保持低位。
- 上网源（wan / wwan / usbwan）随时增删，整形自动跟随，不需要手动改配置。

## 2. 为什么不能直接把 SQM 挂在 wan 上

SQM 的下载方向是「wan ingress → IFB → cake」。tc ingress 钩子执行在
netfilter PREROUTING **之前**，此时 DNAT 尚未发生，包的目标地址仍是路由器的
WAN 地址；IFB 上的包也没有关联 conntrack。

cake 的按主机分组完全依赖 conntrack，源码可证（`net/sched/sch_cake.c`）：

```c
static bool cake_update_flowkeys(struct flow_keys *keys, const struct sk_buff *skb)
{
	struct nf_conntrack_tuple tuple = {};
	bool rev = !skb->_nfct, upd = false;
	...
	if (!nf_ct_get_tuple_skb(&tuple, skb))
		return false;
```

`nf_ct_get_tuple_skb()` 在 `skb->_nfct` 为空时直接返回 false。所以即便给 cake
加上 `nat dual-dsthost`，wan ingress 上的所有流也只会归到同一个「主机」
（WAN 地址），**dual-dsthost 静默退化成按流均分**。一台设备开 8 个连接下载，
仍然能压过只有 1 个连接的设备。

这也解释了仓库里早先的注释「SQM 挂在 wan，98M → 实测 46M」：那套方案既有上述
语义问题，又在 wan 上额外吃了一次 IFB 转发开销。

## 3. 方案：把整形锚定在 br-lan

br-lan 上的方向天然带着真实主机地址：

| 方向 | 对应业务 | 可用信息 | cake 选项 |
|---|---|---|---|
| br-lan **egress**（root qdisc） | 客户端**下载** | 已过 DNAT，目的即真实内网 IP | `dual-dsthost` |
| br-lan **ingress**（IFB） | 客户端**上传** | 未过 SNAT，源即真实内网 IP | `dual-srchost` |

实测确认了方向归属（50 MB 下载期间用 `tc -s` 计数）：

- br-lan root（egress）`Sent` 增长 **+54.8 MB** → 下载载荷
- ifb4br-lan（ingress）`Sent` 增长 **+2.0 MB / 27k 包**（约 75 B/包）→ ACK，即上行方向

好处：整形点与上行源解耦。换 wan / wwan / usbwan 时 qdisc 不需要搬动，只需改
`bandwidth` 一个数字。

## 4. 方向映射是反的（重要）

SQM 的字段是相对接口定义的，挂到 br-lan 后语义反转：

- `sqm.lan.download` → 整形 br-lan **ingress** → 客户端**上传**
- `sqm.lan.upload` → 整形 br-lan **egress** → 客户端**下载**

`sqm_uplinks` 里的 `download` / `upload` 则按运营商视角书写（某条上行源的
下行/上行能力），`sqm-uplink-sync` 负责交叉映射。

## 5. 带宽档位

`wan` 口协商 100 Mbit，实测净荷约 87 Mbit；校园交换机侧上行约 55~65 Mbit 有效
吞吐（单连接被端点限速，多连接才能打满，所以用路由侧 `wan` 计数器才测得准）。

| 方向 | 设定 | 依据 |
|---|---|---|
| 下载 | 85000 kbit | 低于实测天花板，让 cake 成为瓶颈，排队留在本地 |
| 上传 | 55000 kbit | 上传满速时网关出现 12% 丢包 / 35ms，压到 55M 后降为 0% / 9.6ms |

调参只改 `/etc/config/sqm_uplinks`，2 分钟内由 cron 生效，或立刻执行
`/usr/sbin/sqm-uplink-sync`（走 `tc qdisc change`，不断流）。

## 6. 上行源自适应

`sqm-uplink-sync` 的逻辑：

1. `ip route get 1.1.1.1` 取当前出口设备；
2. 用 `ubus call network.interface.*` 反查逻辑接口（`l3_device`）；
3. 查 `sqm_uplinks` 得到该源的下行/上行能力；
4. 交叉写入 `sqm.lan.upload` / `sqm.lan.download`，并用 `tc qdisc change` 热更新；
5. 表里没有的源按链路速率的 90% 兜底并记日志；取不到合理值则**保持原状**，
   并有 `>= 1000 kbit` 的合理性下限，防止误读把全网限速。

触发点：`ifup` / `ifdown` 事件（含延迟 4s 复查一次，等待 mwan3 收敛）、开机
`rc.local`、以及每 2 分钟的 cron 兜底。

实测切换（`ifdown wan` → `ifup wan`）：

```
断 wan 后 : caps dl=15000 ul=20000  (跟到 phy0-sta0 / wwan)
           br-lan 85M → 15M, ifb 55M → 20M
恢复 wan : caps dl=85000 ul=55000,  qdisc 回到 85M/55M, 外网 22.9ms
```

期间 mwan3 报告 `wwan is offline`，所以没有真正接管——那是认证/Wi-Fi 侧的
问题（见 `WWAN_STA_WATCHDOG.md`），不是整形的问题。

## 7. 实测对比（满载下载）

| 指标 | 整形前 | 整形后 |
|---|---|---|
| 网关延迟（路由侧） | 2.1 → 平均 34 ms / 峰值 76 ms | 2.1 → **平均 4.4 ms / 峰值 9.1 ms** |
| 外网延迟（路由侧） | 平均 108 ms / 峰值 203 ms，25% 丢包 | **平均 26.0 ms / 峰值 31.5 ms，0% 丢包** |
| 吞吐 | ~87 Mbit | 65~86 Mbit（受镜像端限制） |
| 路由 CPU | idle 63%（softirq 21%） | idle 63%（softirq 24%），无额外压力 |

## 8. 验证命令

```sh
# 整形是否在位、参数是否正确
tc qdisc show dev br-lan            # cake ... dual-dsthost
tc qdisc show dev ifb4br-lan        # cake ... dual-srchost
tc filter show dev br-lan parent ffff:

# 队列是否真的在限速（overlimits 增长才算生效）
tc -s qdisc show dev br-lan | head -3

# 当前出口与档位
ip route get 1.1.1.1
uci get sqm.lan.upload; uci get sqm.lan.download

# 自适应日志
logread -e sqm-uplink | tail
```

三台设备各跑一个下载，观察 `nlbwmon` 或 LuCI 的实时速率，应看到大致各占 1/3；
只留一台时它能拿满链路（cake 的 work-conserving 行为，空闲主机不占份额）。

## 9. 已知限制

- **局域网互传会被限制在链路上限**：br-lan 上的整形不区分「去外网」还是
  「去隔壁设备」，1 G 有线口之间的互传同样受 85 Mbit 约束。若需保留 LAN 满速，
  要改成 nft 打标 + `fw` 过滤只把外网流量重定向到 IFB，复杂度和环路风险都上升。
- **路由器自身流量不整形**（`opkg`、`ntp`、ZeroTier 自身等），量小可忽略。
- `linklayer 'ethernet'` 对 cake 实际不生效（未设
  `linklayer_adaptation_mechanism`），cake 显示 `noatm overhead 0`。当前链路
  85 Mbit 的 IP 速率对应 L2 约 85.8 Mbit，仍在 100 Mbit 之下，不需要额外扣减。
- 本机内核未编译 `veth` / `macvlan`，无法在路由器上伪造第二台主机做端到端
  分流比例测试；按主机分组的前提（钩子位置）已用计数器实证。
