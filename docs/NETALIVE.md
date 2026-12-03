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
netalive interfaces [--json] 出口候选列表
netalive version
```

## 测速源

### 下行（公共可用，2026-12 从校园网出口实测）

| 源 | 实测 | URL |
|---|---|---|
| 阿里云镜像 | ~10 Mbps | `https://mirrors.aliyun.com/ubuntu/ls-lR.gz` |
| 华为云镜像 | ~2 Mbps | `https://mirrors.huaweicloud.com/ubuntu/ls-lR.gz` |
| 腾讯云镜像 | ~3 Mbps | `https://mirrors.cloud.tencent.com/ubuntu/ls-lR.gz` |
| 北外镜像 | ~3 Mbps | `https://mirrors.bfsu.edu.cn/ubuntu/ls-lR.gz` |

任何大文件 URL 都可用；镜像站对此类访问友好。HTTPS 有 TLS CPU 开销
（MT7621 上 2 Mbps 约 15% 单核），在意可用纯 HTTP 源。

### 上行（需自建）

公共互联网上没有稳定的国内上行接收端（Cloudflare `__up` 在本网络被 403，
LibreSpeed 公共实例多为境外且不稳定）。推荐在任意国内 VPS 上跑
`librespeed/speedtest-go`（单二进制，同时提供上/下行端点）：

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

临时验证可用任何"读 body 且返 2xx"的 HTTP 服务；不读 body 就立即响应的
（如 nginx `return 204`）会让客户端中途断管，不推荐。

## 已知约束

- **flow offloading 必须关闭**：旁路 netfilter postrouting，other 统计失真。
  ruijie-auth 的 uci-defaults 已全局关闭；netalive 检测到开启时在状态页警告。
- **饥饿边界**：keep 值建议 ≤ 链路带宽 1/4，否则自己的流可能压低其他设备
  流量、造成"看似空闲"的死角。V1 不做额外守卫。
- 多出口合并口径判定（不按出口分别判闲）；IPv4/v6 均计入（inet 表）。
- DNS 查询走本机 dnsmasq（127.0.0.1），不出出口、不影响判定；极端情况
  （无 dnsmasq 直查外网）计入 other，量级可忽略。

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

## 实测记录（2026-12-03，R3G / 24.10.0）

- 计费：家庭真实下载 66.9 Mbps 全部计入 other_rx，self 为 0。
- probe：`--mbps 4` → 4.02 Mbps、3.56s 墙钟（3s 采样+连接），限速器零漂移。
- 激活：keep_down=2 → 阿里云源 2.00 Mbps 稳定运行，内核计数与上报一致。
- 让行：LAN 客户端开下载 → 立即杀流进入冷却，原因入档；冷却后持续监测，
  忙碌期间（4-5 Mbps）不再激活。
- 配置热重载：commit 后 ≤2s 生效（停流回 watch）。
- LuCI：三视图 200、zh-cn lmo 编译加载、menu.d 注册。
