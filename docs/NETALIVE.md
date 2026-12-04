# netalive —— 校园网活跃保持

OpenWrt 插件：仅在其他设备空闲时产生受限速的持续哑流量（类似不间断测速），
防止校园网因线路空闲踢人。流量全程不落闪存，其他设备一用网立即让行。

- 本体：`openwrt/netalive/`（Go，纯用户态，依赖仅 firewall4/nftables）
- LuCI：`openwrt/luci-app-netalive/`（三页 + zh_Hans）
- 构建：`sh scripts/build-ipk-netalive.sh`（默认 mipsel_24kc，`GOARCH=` 可改）
- 产物：`build/ipk/netalive_<版本>_<架构>.ipk`，并镜像到 `ipk/` 树

## 工作原理

### 自身流量识别（防震荡的核心）

netalive 的每个 HTTP 连接在 socket 层打 `SO_MARK 0x4E41`（需 root，procd
常驻）。独立 nft 表 `inet netalive` 做四路计数：

```
chain mkct    hook output      meta mark 0x4e41 → ct mark set 0x4e41   # 让回程也带标记
chain acct_tx hook postrouting oifname @egress mark 命中 → self_tx；否则 other_tx
chain acct_rx hook prerouting  iifname @egress ct mark 命中 → self_rx；否则 other_rx
```

- 上行：socket mark 直接命中；**下行回程**靠 conntrack 标记在 prerouting 认出。
- self/other 拆分是内核级精确值，不是估算 → 自身流量永远不会触发"忙碌"，
  从根上杜绝"自己把自己挤下线/反复开关"的震荡。
- 表在 daemon 停止时删除，启动时重建，不碰 fw4。

### 状态机

```
watch ──(连续3次采样<空闲下限,共6s)──► probe ──(逐源3s探测排序)──► active
  ▲                                                              │
  │◄──(5s冷却)── 立即让行(单次采样≥下限,≤2s) ◄────────────────────┤ 源失败→轮换
  └──────────── 全源失败 → 60s退避 → 重新probe ──────────────────┘
```

- 空闲判定用 6s 滑动窗口均值；让行判定用最近 2s 即时值（非对称迟滞）。
- 探测限速为保持值的 2 倍，同样打标，不污染判定。
- 配置热重载：UCI commit 后 2s 内生效（mtime 监视），无需重启服务。
- 出口接口每周期经 ubus 逻辑接口 → l3_device 解析，USB 网卡重绑自动跟随。

### 流量发生

| | 上行 | 下行 |
|---|---|---|
| 形式 | POST（chunked，application/octet-stream）随机数据流 | GET，读入即丢 |
| 内容 | 4 MiB 随机块（60s 重生成）循环 | 远端任意数据 |
| 限速 | 令牌桶写入 pacing，≤ keep_up | 读取 pacing + TCP 背压，≤ keep_down |
| 闪存 | 零写入（全内存） | 零写入（io.Discard） |

### 让行性能实测

其他设备流量超阈值 → 杀流 → 冷却，全程 ≤ 2s（R3G 实测 12:33:48 一轮）。

## UCI 配置

```
config netalive 'main'
    option enabled     '0'    # 启用
    option idle        '1'    # 空闲下限 Mbps（非自身流量 上+下 合计）
    option keep_down   '2'    # 下行保持速率上限 Mbps
    option keep_up     '1'    # 上行保持速率上限 Mbps
    option enable_down '1'
    option enable_up   '1'
    list egress        'wan'  # 逻辑口名或设备名，可多条

config downsource             # 下行源：大文件 GET 目标
    option name '阿里云镜像'
    option url  'https://mirrors.aliyun.com/ubuntu/ls-lR.gz'
    option enabled '0'

config upsource               # 上行源：能吞长 chunked POST 的端点
    option name '自建 sink'
    option url  'http://vps:8989/backend/upload.php'
    option enabled '1'
    # option method 'PUT'      # 隐藏转义口，默认 POST
```

列表顺序即故障轮换优先级（LuCI 页面可拖拽排序）。

## CLI

```
netalive status [--json]     运行状态（读 /var/run/netalive/status.json）
netalive monitor             实时四路速率观察
netalive probe [--direction down|up] [--url URL] [--mbps N] [--seconds N]
netalive nodes [--csv URL] [--direction down|up] [--probe N] [--keep N]
              [--seconds N] [--dry] [--json]    从 speedtest.cn 节点池导入
netalive interfaces [--json] 出口候选列表
netalive version
```

## 测速源

### 下行（公共可用，2026-12 从校园网出口实测）

| 源 | 实测 | URL |
|---|---|---|
| 苹果 CDN | ~4 Mbps 探测上限 | `http://updates-http.cdn-apple.com/2019WinterFCS/fullrestores/041-39257/32129B6C-292C-11E9-9E72-4511412B0A59/iPhone_4.7_12.1.4_16D57_Restore.ipsw` |
| 阿里云镜像 | ~10 Mbps | `https://mirrors.aliyun.com/ubuntu/ls-lR.gz` |
| 华为云镜像 | ~2 Mbps | `https://mirrors.huaweicloud.com/ubuntu/ls-lR.gz` |
| 腾讯云镜像 | ~3 Mbps | `https://mirrors.cloud.tencent.com/ubuntu/ls-lR.gz` |
| 北外镜像 | ~3 Mbps | `https://mirrors.bfsu.edu.cn/ubuntu/ls-lR.gz` |

苹果 CDN 的 2.9 GiB 固件包是首选：alikunlun CDN 国内节点、纯 HTTP 零 TLS
CPU 开销、单文件几乎永远下不完 = 一条长连接跑到底。任何大文件 URL 都可用。

### 上行：节点池导入（speedtest.cn）

上行接收端在公共互联网上没有稳定常设，但有 speedtest.cn 的云测节点池
（spiritLHLS/speedtest.cn-CN-ID 每日刷新的 CSV，含 uploadUrl）。导入流程：

```sh
# 路由器上，或 LuCI 源列表页点“从节点池导入”
netalive nodes                          # 上行，探测 8 个候选，写最好的 3 条
netalive nodes --direction down --probe 12   # 下行同理
```

实现细节（为什么这样做）：

- **列表经 jsdelivr 镜像拉取**（`cdn.jsdelivr.net/gh/spiritLHLS/
  speedtest.cn-CN-ID@main/CN.csv`）——校园网直连 raw.githubusercontent 不通，
  jsdelivr 实测可达。
- **用公共 DNS 解析节点域名**（223.5.5.5 / 119.29.29.29）——校园 DNS 对
  jsinfo.net 区域直接 NXDOMAIN。
- **URL 重写为解析后的 IP 入 UCI**——运行时流不再依赖任何解析器；代价是
  节点换 IP 后源会失效（表现为该源轮换失败），重新跑一次导入即可。
- 探测限速 2× 保持值、每节点 2s；写入走单个 `uci batch`，守护 2s 内自动生效；
  URL 重复自动跳过。
- LuCI 两个源页面都有“从节点池导入”按钮，模态框展示实测速率，约 30-60 秒
  （候选多为半死节点时更久，每死节点最多耗 17s 探测超时）。

2026-12-03 实测：57 个在册节点中从本校园网视角仅南京电信节点可用
（上行 2.10 Mbps）。池子质量随时间变化，导入命令随时可重跑。

### 上行：自建（更稳的替代）

在任意国内 VPS 上跑 `librespeed/speedtest-go`（单二进制，同时提供上/下行
端点）：

```sh
# VPS 上（amd64 示例；release 页按架构取）
wget https://github.com/librespeed/speedtest-go/releases/latest/download/speedtest-go_linux_amd64.tar.gz
tar xzf speedtest-go_linux_amd64.tar.gz
./speedtest-go --enable-upload --port 8989    # systemd 托管或 nohup

# 路由器 LuCI「上行测速源」添加：
#   http://<vps>:8989/backend/upload.php
# 顺手还能加一条下行源：
#   http://<vps>:8989/backend/garbage.php?ckSize=100
```

## 速率语义：keep 是上限，不是指标（0.4.0）

`keep_down` / `keep_up` 只做**限速**：实际速率小于等于它就合格，不要求跑满。

- 源跑不满 keep（例如 keep 15、源只有 2 Mbps）仍然会被采用，以它自己的能力
  持续出流。这对"保持活跃"是对的：有流量就够，不必达到某个速度。
- 只有探测后低于 `probe_min`（默认 **0.5 Mbps**）的源才判为死源丢弃。
  这个值可以在 UCI 里改：`option probe_min '1'`。
- 0.3.x 及以前的门槛是"实测 ≥ keep"，keep 设 40 时几乎筛掉了所有公共上行源
  —— 已修正。

## 上行源：实测与导入（0.4.0）

`netalive nodes` 现在默认合并 CN/电信/联通/移动 四张表（去重后 ~90 个候选），
DNS 解析与探测都并行（默认并发 6），整池约 30 秒。

2026-12-04 从一台有外网的 Linux 主机实测 322 个 speedtest.cn 端点：

- **119 个实际接收 ≥1 MiB 数据**；其余连不上。
- 未回包的端点（curl `http_code=000` 但 `size_upload` 有值）**不是故障**：
  这类服务器读完 body 才响应，长连接灌流时正合适。
- 合并池导入结果（写入 R3G，共 9 个上行源）：

  | 源 | 地址 |
  |---|---|
  | 电信 江苏南京（校园实测可用） | `http://115.169.22.22:8080/upload` |
  | 华数 浙江杭州 | `http://30.250.2.182:8080/upload` |
  | 电信 浙江杭州 | `http://61.130.56.1:8080/upload` |
  | 电信 浙江宁波 | `http://61.153.82.77:8080/upload` |
  | 电信 四川成都 ×2 | `http://182.144.10.70:8080/upload` / `182.150.190.70` |
  | 重庆广电 | `http://117.59.115.2:8080/upload` |
  | 联通 天津 | `http://61.181.69.131:8080/upload` |
  | 联通 北京 | `http://124.65.21.31:8080/upload` |

- **注意**：speedtest.cn 节点多为 ISP 内网/本地节点，可达性与"从哪条线路访问"
  强相关。上表是"从另一条线路"验证的结果；路由器在认证恢复后会自己再探测
  一遍并按实测排序，不可达的会被自动跳过。要在校园线路上重新挑源：

  ```sh
  netalive nodes --direction up --keep 6      # 约 30 秒
  ```

- 上行源普遍不快（1–30 Mbps），但对保持活跃足够；VM 端实测：keep 10 时
  华数节点跑满 10 Mbps；keep 50 时同一节点以自身 29.5 Mbps 稳定运行，不轮换。

## 失败处理：无限重试 + 指数退避（0.4.2）

任何失败——探测无可用源、连接失败、流中断、源全部耗尽——都会**无限重试，没有
次数上限**。等待时间按指数增长，**封顶 64 秒**：

```
第 1 次 2s → 2: 4s → 3: 8s → 4: 16s → 5: 32s → 6 及以后: 64s
```

一次成功即把计数归零，下次失败重新从 2s 起。

UCI 可调：

```
option backoff_base '2'    # 起始间隔（秒）
option backoff_max  '64'   # 封顶（秒）
```

**方向级隔离**：上下行各自重试。一个方向源耗尽时，另一个方向继续出流，不会被
连带停掉；耗尽的方向按上面的阶梯单独重探测，恢复后自动接回。实测（R3G）：

```
08:24:54 方向 up 全部测速源已耗尽        ← 下行 50 Mbps 未受影响
08:24:56 方向 up 的源已耗尽，2s 后重试（第 1 次）
08:25:00 方向 up 开始重试探测
08:25:14 方向 up 重试成功，恢复出流      ← 上行回到 5.85 Mbps
```

阶梯实测（把上行源临时换成必死地址）：

```
2s → 4s → 8s → 16s → 32s → 1m4s → 1m4s …（一直继续）
```

只有**两个方向都**无源时才整体进退避，且同样按这个阶梯无限重试。

## 已知约束

- **flow offloading 必须关闭**：旁路 netfilter postrouting，other 统计失真。
  ruijie-auth 的 uci-defaults 已全局关闭；netalive 检测到开启时在状态页警告。
- **饥饿边界**：keep 值建议 ≤ 链路带宽 1/4，否则自己的流可能压低其他设备
  流量、造成"看似空闲"的死角。V1 不做额外守卫。
- 多出口合并口径判定（不按出口分别判闲）；IPv4/v6 均计入（inet 表）。
- DNS 查询走本机 dnsmasq（127.0.0.1），不出出口、不影响判定；极端情况
  （无 dnsmasq 直查外网）计入 other，量级可忽略。
- HTTPS 源有 TLS CPU 开销（MT7621 上 2 Mbps 约 15% 单核），优先选纯 HTTP
  源（苹果 CDN、speedtest.cn 节点、自建 sink 都是 HTTP）。
- speedtest.cn 节点 IP 会轮换：导入的 IP 源失效时表现为源轮换失败，
  重跑 `netalive nodes` 或点 LuCI 导入按钮即可。

## 构建与安装

```sh
# Ubuntu VM（需 Go、python3、nft 验证可选）
cd openwrt
VERSION=0.1.0 COMMIT=$(git rev-parse --short HEAD) sh scripts/build-ipk-netalive.sh

# 路由器（scp 不带 sftp-server，用 ssh 管道）
ssh root@10.0.1.1 'cat > /tmp/netalive.ipk' < build/ipk/netalive_*.ipk
ssh root@10.0.1.1 'opkg install /tmp/netalive.ipk'
```

`/etc/config/netalive` 是 conffile，升级保留。测试：
`go test ./...`（probe/streamer 集成测试需 root 的 SO_MARK，VM 直跑）。

## 实测记录（2026-12-03，R3G / 24.10.0，netalive 0.2.0）

- 计费：家庭真实下载 66.9 Mbps 全部计入 other_rx，self 为 0。
- probe：`--mbps 4` → 4.02 Mbps、3.56s 墙钟（3s 采样+连接），限速器零漂移。
- 激活：keep_down=2 → 阿里云源 2.00 Mbps 稳定运行，内核计数与上报一致。
- 让行：LAN 客户端开下载 → 立即杀流进入冷却，原因入档；冷却后持续监测，
  忙碌期间（4-5 Mbps）不再激活。
- 配置热重载：commit 后 ≤2s 生效（停流回 watch）。
- LuCI：三视图 200、zh-cn lmo 编译加载、menu.d 注册。
- 苹果 CDN 源：4.07 Mbps@4 限速、纯 HTTP（CPU 0.18s/0.16s，对比 HTTPS 源
  1.12s）。
- 节点池导入：jsdelivr 拉取 + 公共 DNS + IP 重写 + 探测写入全通；从本网
  络 57 节点中仅南京电信可用（2.10 Mbps 上行）。
- **上行 E2E**：双方向同跑，自身 ↑ 1.00（南京节点，精确=keep_up）/
  ↓ 2.94 Mbps（苹果 CDN），内核 self 计数同步增长。

## 时间段生效（0.3.0）

```
option window_enabled '1'
option window_start '1320'   # 22:00（自午夜起分钟数）
option window_end '360'      # 06:00；可跨午夜；start == end 表示全天
```

窗口外引擎进入 `paused`（时间段外暂停）状态：不探测、不产生流量，
LuCI/CLI 状态显示当前"在内/在外"（时间以 HH:MM 显示）。

### 与认证器暂停时段互补

锐捷认证器有"认证关闭时段"（`/etc/config/ruijie-auth` 的
`quiet_window/quiet_start/quiet_end`，当前 00:00-06:00）。netalive 应
只在该时段之外保持活跃，否则等于给一条认证已停的链路刷无意义流量。
一条命令自动取互补：

```sh
netalive window --from-auth      # 认证器 00:00-06:00 → netalive 06:00-24:00
netalive window --start 420 --end 1380   # 或手工指定
netalive window --disable        # 不需要限制时
```

认证器暂停时段改了，重跑 `--from-auth` 即可，不必手算分钟。窗口判断由 daemon 完成
（procd 注入 `TZ=Asia/Shanghai` + 二进制内嵌 tzdata——OpenWrt 无系统
zoneinfo，Go 静态二进制不带 tzdata 会退回 UTC，日界会差 8 小时），
并写入 status.json 的 `window.in_window`，CLI/LuCI 只读不自行判断。

## 流量统计（0.3.0）

日/周/月/总四桶，按自然日（本地时区）、周一、自然月滚动；数据在
内存累积，**最多每 30 分钟 + 关停时**原子写入 `/etc/netalive/stats.json`
（闪存磨损可忽略；硬崩溃最多丢 30 分钟统计）。`netalive status` 与
LuCI 基本设置页的状态面板均显示四行。统计自 0.3.0 起计，重启/升级
保留。

## LuCI 读取状态的约定（0.3.2 起）

LuCI 页面**不要**用 `fs.read` 读 `/var/run/netalive/status.json`：rpcd 在匹配
ACL 路径前会解析软链，而 OpenWrt 的 `/var/run` 指向 `/tmp/run`，所以 ACL
里写 `/var/run/...` 永远匹配不上，请求被拒且 `.catch` 静默后页面只剩 `-`。
统一走 `fs.exec('/usr/sbin/netalive', ['status','--json'])`（与
ruijie-auth 概览页一致），ACL 只需 `exec` 权限。

另外页面内的数值格式化不要依赖 `String.prototype.format`：LuCI 的 printf
子集各版本支持不一（`%.2f`/`%02d` 可能原样输出），`fmtMbps/fmtBytes/
fmtMinute` 已改为显式拼接。
