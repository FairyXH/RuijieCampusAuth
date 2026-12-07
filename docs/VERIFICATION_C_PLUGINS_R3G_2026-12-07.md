# R3G C 插件交付验证报告（2026-12-07）

对象：`ruijie-auth`（锐捷认证）与 `netalive`（网络保活）的 C 实现，
运行于小米路由器 3G（10.0.1.1，OpenWrt 24.10.8 / 6.6.144 / mipsel_24kc）。

结论：**两插件功能可用、资源稳定；验证中发现 3 个缺陷，均已修复为
c3 并部署复验通过。** 配置测试全部按 md5 还原，最终设备状态与测试前
一致。原始证据保存在 `logs/verify-2026-12-07/`（本地，不入库）。

---

## 1. 环境与版本

| 项 | 值 |
|---|---|
| 设备 | Xiaomi Mi Router 3G，10.0.1.1，OpenWrt 24.10.8 r29233 |
| 内核 | 6.6.144，mipsel_24kc |
| 验证前 | `ruijie-auth 0.15.0-c2`、`netalive 0.5.0-c2` |
| 验证后 | `ruijie-auth 0.15.0-c3`、`netalive 0.5.0-c3`（本次修复版） |
| 认证 | EAP-MD5，device=wan，服务器 `00:1a:a9:17:ff:ff` |
| 保活 | enabled=1，egress=wan，窗口 06:00–24:00，keep 50/8 Mbps |

原始版本输出：

```text
ruijie-auth 0.15.0-c3 commit=0.15.0-c3 cc=13.3.0 linux/mips
netalive 0.5.0-c3 commit=0.5.0-c3 2026-12-07
```

## 2. 验证方法与安全措施

- 测试前把 `/etc/config/{ruijie-auth,netalive,network,wireless}`、
  `/etc/ruijie-auth/`、`/etc/netalive/`、两个 status.json、
  `nft list table inet netalive` 备份到设备 `/tmp/verify-baseline/`，
  记录 md5；每轮增删改后从备份还原并复核 md5。
- 控制类测试（logoff/pause/MAC 变更）会短暂影响认证，均在测试后
  恢复并确认重新认证成功。
- 因果实验（移走 hotplug 钩子 75 秒）后立即恢复，钩子 md5 与源文件
  一致：`d095e6b7c648ca4d6b02fab0c40e01a5`。
- 最终配置 md5（与基线逐字节一致）：

```text
bc26d97cddfdb7f319e1304472d884d4  /etc/config/ruijie-auth
705143df1c19831ec6197c840a59d847  /etc/config/netalive
57b65ceef3e2f6b6db05a22518e71524  /etc/config/network
```

认证账号在本文中脱敏为 `S12016***`。

---

## 3. 发现并修复的缺陷

### 3.1 netalive 窗口/统计按 UTC（移植回归）

**现象**：本地 12:00 时 `netalive status` 显示 `04:00`，窗口
`06:00-24:00` 判定为“在外”，保活全天处于 `paused`；`saved_at` 同样
是 UTC。

```text
Mon Dec  7 12:00:34 +08 2026
"time": "2026-12-07 04:00:33"
"message": "时间段外（06:00-24:00），暂停"
"window": { "start": 360, "end": 1440, "in_window": false }
```

**根因**：镜像无 `/usr/share/zoneinfo`、无 `/tmp/localtime`；
`TZ=Asia/Shanghai` 对 musl 不可解析。Go 版二进制内嵌 tzdata，C 版
直接 `localtime_r()`，回退 UTC。`in_window()`、`wall_now_str()`、
`stats_roll()`、`saved_at` 全部受影响。

**修复**：`util.c` 新增 `wall_localtime()`：TZ 为无法解析的时区名时
读取 `/etc/TZ`（`<+08>-8`）计算东偏移，再 `gmtime_r(now+east)`；
`stats.c` 的日/周/月键改走同一函数。

**复验（c3）**：

```text
Mon Dec  7 12:19:40 +08 2026
"time": "2026-12-07 12:19:40"
"state": "watch"
"window": { "enabled": true, "start": 360, "end": 1440, "in_window": true }
stats.json: "saved_at":"2026-12-07 12:19:35"
```

### 3.2 ruijie-auth 无关链路事件导致认证抖动（稳定性）

**现象**：认证每 20–30 秒重建一次；14 小时 `success_count=1988`，
日志约 1 MB/小时。

```text
"success_count": 1988
```

**根因**：`/etc/hotplug.d/iface/90-ruijie-auth` 对任何非 LAN 的
ifup/ifdown 都执行 `ruijie-auth reload`；本机 wwan（phy0-sta0）被
wwan-watchdog 高频重连，`logread` 每 20–30 秒出现
`ifup of wwan`，每次 reload 都中止当前 EAP 会话。

**因果验证**：移走钩子 75 秒，认证日志条数不变；恢复钩子 45 秒后
增加 6 次。

```text
T0 11:31:53 authenticated_lines=208
T1 11:33:09 authenticated_lines=208   (75s 无钩子)
T2 11:34:19 authenticated_lines=214   (恢复钩子 45s 后)
```

**修复**：配置 `device` 为固定列表时，只有事件接口/设备命中列表才
reload；`device=auto` 保持原行为。

**复验（c3，61 秒）**：wwan 仍抖动，但认证零重建。

```text
T0 12:18:06 auth=393 wwan_ifup=24
T1 12:19:07 auth=393 wwan_ifup=26
auth_delta=0 wwan_delta=2
```

### 3.3 netalive `probe --direction` 未校验（输入正确性）

`--direction sideways` 此前静默按双向探测；修复后与 `nodes` 一致：

```text
--direction 只支持 down 或 up
exit=2
```

---

## 4. ruijie-auth 功能矩阵

### 4.1 CLI 只读功能

| ID | 功能 | 命令 | 期望 | 实测原始证据 | 判定 |
|---|---|---|---|---|---|
| A01 | 版本 | `version` | 打印版本/平台 | `ruijie-auth 0.15.0-c3 commit=0.15.0-c3 cc=13.3.0 linux/mips` | 通过 |
| A02 | JSON 状态 | `status --json` | 合法 JSON，含 state/account/server/properties | `"state":"authenticated"`、`"server":"00:1a:a9:17:ff:ff"`、10 个 properties | 通过 |
| A03 | 文本状态 | `status` | 单行中文状态 | `已认证 | 认证成功: 欢迎使用厦门华厦学院网络 | S12016*** | wan | 00:1a:a9:17:ff:ff | EAP-MD5` | 通过 |
| A04 | 账号池 | `accounts --json` | 列表，不含密码 | `[{"section":"","username":"S12016***","note":"…","enabled":true,"active":true}]` | 通过 |
| A05 | 服务器列表 | `servers list --json` | mac/次数/锁定状态 | `"mac":"00:1a:a9:17:ff:ff"`、`"success_count":1988`、`"locked":false` | 通过 |
| A06 | 探测缓存 | `discovery show --json` | interface/mac/server_mac | `"interface":"wan"`、`"server_mac":"00:1a:a9:17:ff:ff"` | 通过 |
| A07 | 接口枚举 | `interfaces --json` | 候选设备与角色 | `{"name":"wan","logical":"wan6","carrier":true,"is_wan":true}` 等 | 通过 |
| A08 | 自动接口 | `interfaces --json --auto` | 只列 auto 会选的接口 | 输出 `phy0-sta0` 与 `wan` 两项，均 `is_wan:true` | 通过 |
| A09 | MAC 查询 | `mac show --json` | configured/effective | `"configured":"00:E0:4C:88:66:88"`、`"effective":"00:e0:4c:88:66:88"` | 通过 |
| A10 | 档案列表 | `profile list --json` | 合法数组 | `[]`（设备无已安装档案） | 通过 |
| A11 | 档案查看 | `profile show --file <json>` | 回显规范化 JSON | `{"name":"验证档案","auth_mode":"EAPMD5","service_name":"TestSvc",…}` | 通过 |
| A12 | 日志 | `log --lines 400` | 400 行以内 | `wc -l = 400`，末行为 `authenticated | 认证成功…` | 通过 |
| A13 | 自检 | `selftest` | 6 项全过 | rc4/md4/mschapv2/private-tail/obfuscate/private-properties 全部“通过”，末行“自检通过” | 通过 |
| A14 | 外网探测 | `probe [--device wan]` | DNS 探测结果 | `DNS 探测: 在线`（指定 wan 时含 `出口设备: wan`） | 通过 |
| A15 | 私有尾 | `tail --username … --password … --mac …` | 输出 hex 尾 | `len=565`（默认 IP 0.0.0.0；长度随 IP/字段变化，selftest 固定向量 569） | 通过 |
| A16 | 未知命令 | `frobnicate` | 用法 + exit 2 | 打印用法，`未知命令: frobnicate`，`exit=2` | 通过 |
| A17 | 缺失状态文件 | `status --json --file /tmp/…` | 明确 stopped | `{"state":"stopped","message":"服务未运行",…}`，exit 0 | 通过 |
| A18 | 临时配置账号 | `accounts --config /tmp/… --json` | 解析临时配置 | `[{"username":"u1",…}]` | 通过 |
| A19 | 非法 MAC | `mac set --section wan not-a-mac` | 报错且不写入 | `MAC 地址无效: not-a-mac`，exit 1；`network.wan.macaddr` 保持原值 | 通过 |
| A20 | 非法档案 | `profile import --file bad.json` | 报错且不落盘 | `档案 JSON 解析失败…`，exit 1；目标配置未创建 | 通过 |
| A21 | 缺失配置 | `accounts --config /tmp/no-such` | 空池（同 Go 默认） | `[]`，exit 0 | 通过 |

### 4.2 控制命令

| ID | 功能 | 命令 | 期望 | 实测原始证据 | 判定 |
|---|---|---|---|---|---|
| B01 | 暂停 | `pause` | state=paused，幂等 | `成功`；`paused | 认证已暂停`；再次 pause 仍 `成功`/paused | 通过 |
| B02 | 恢复 | `resume` | 重新认证成功 | `authenticated | 认证成功: 欢迎使用厦门华厦学院网络` | 通过 |
| B03 | 注销 | `logoff` | state=idle | `idle | 已注销，等待操作` | 通过 |
| B04 | 立即认证 | `auth` | 重新认证 | `authenticated | 认证成功…` | 通过 |
| B05 | 重载 | `reload` | 不换 PID，保持在线 | `pid 6908 -> 6908`；`authenticated` | 通过 |
| B06 | 已认证时 auth | `auth` | 成功或安全重试 | `成功`，状态保持 authenticated | 通过 |
| B07 | 守护停止时控制 | `pause` | 明确“未运行” | `守护进程未运行: dial unix /var/run/ruijie-auth.sock: connect: connection refused`，exit 1 | 通过 |

### 4.3 配置增删改（全部还原）

| ID | 操作 | 命令/方法 | 实测结果 | 还原核验 | 判定 |
|---|---|---|---|---|---|
| C01 | 新增账号 | `uci add/set … account` + commit | `accounts --json` 由 1 条变 2 条，`"username":"testuser","enabled":false` | 删除后 1 条 | 通过 |
| C02 | 修改账号 | 改 `note` + commit | `验证账号` → `验证账号-已修改` | 删除测试段 | 通过 |
| C03 | 删除账号 | `uci delete` + commit | `config account` 计数回到 0 个测试段；账号池 1 条 | md5 复原 | 通过 |
| C04 | 修改设置 | `log_level=debug, timeout=25` + reload | `log_level=debug timeout=25`；状态 authenticated | 复原后 md5 一致 | 通过 |
| C05 | 非法数值 | `timeout=abc` + reload | 原值保留于 UCI；守护进程不崩溃，短暂 retrying 后恢复 | 复原 | 通过 |
| C06 | 档案导入（临时配置） | `profile import --file … --config /tmp/… --json` | 写入 13 个字段，`config_path=/tmp/verify-temp-auth`；实时配置 `profile_name` 仍为原值 | 临时文件删除 | 通过 |
| C07 | 档案导入（实时） | `profile import --file …` | 生成备份 `/etc/config/ruijie-auth.bak-…`；随后 EAP 失败 | 从基线恢复 + reload 后 authenticated | 通过 |
| C08 | 服务器锁定 | `servers lock <mac>` + reload | `"locked":true` | `unlock` → false | 通过 |
| C09 | 服务器重命名 | `servers rename <mac> 验证服务器` | `"name":"验证服务器"` | 由备份还原 | 通过 |
| C10 | 服务器删除 | `servers remove <mac>` | `[]` | 备份还原后列表恢复 | 通过 |
| C11 | 探测缓存清除 | `discovery clear` | 输出 `已清除`，`discovery.json` 删除，`show` 返回 `{}` | 备份还原 | 通过 |
| C12 | 全时静默窗口 | `quiet_window=1, 0..1440` + reload | `paused | 校园网认证关闭时段（00:00-00:00），暂停认证` | 复原后 authenticated | 通过 |
| C13 | 设置 MAC | `mac set --section wan 02:11:22:33:44:55` | UCI 与设备 MAC 均变为该值；`mac show` 一致；认证重试 | 复原 | 通过 |
| C14 | 随机 MAC | `mac random --section wan` | `4e:1d:ab:56:5f:81`（本地管理位），UCI/设备一致 | 复原 | 通过 |
| C15 | 恢复硬件 MAC | `mac clear --section wan` | `macaddr` 删除；设备回落 `50:64:2b:5c:fc:33`（真实硬件 MAC） | 备份网络配置还原为克隆 MAC | 通过 |

> MAC 测试后服务器短暂拒绝（`用户不允许在该接入地区使用本服务!`）。
> 恢复原 MAC 并执行一次 `logoff` → `auth` 后立即恢复，属服务器侧
> 旧会话/绑定行为，非插件错误。

### 4.4 服务与自启

| ID | 操作 | 实测结果 | 判定 |
|---|---|---|---|
| D01 | `stop` | 状态 `已停止 | 服务停止`，无 daemon 进程 | 通过 |
| D02 | `start` | 新 PID，`authenticated` | 通过 |
| D03 | `restart` | PID `26783 → 27524`，最终 authenticated | 通过 |
| D04 | `disable` | `/etc/rc.d/S95ruijie-auth` 被移除 | 通过 |
| D05 | `enable` | 链接恢复，指向 `../init.d/ruijie-auth` | 通过 |
| D06 | `ruijie-disguise restart` | exit 0；disguise=off 时无进程（符合配置） | 通过 |

### 4.5 LuCI 页面 — 逐按钮（按钮动作 = 表中命令，均实机执行）

| 页面 | 控件/按钮 | 实际动作 | 实测证据 | 判定 |
|---|---|---|---|---|
| 概览 | 状态面板（3s 轮询） | `ruijie-auth status --json` | 合法 JSON，properties 10 条 | 通过 |
| 概览 | 立即认证 | `ruijie-auth auth` | 成功，authenticated | 通过 |
| 概览 | 注销 | `ruijie-auth logoff` | idle | 通过 |
| 概览 | 暂停 | `ruijie-auth pause` | paused，幂等 | 通过 |
| 概览 | 恢复 | `ruijie-auth resume` | authenticated | 通过 |
| 概览 | 重载配置 | `ruijie-auth reload` | PID 不变，authenticated | 通过 |
| 账号 | 新增（Add） | `uci add ruijie-auth account` + 字段 + commit | 2 条账号，密码不入 JSON | 通过 |
| 账号 | 删除（Remove） | `uci delete` + commit | 回到 1 条 | 通过 |
| 账号 | 保存（Save） | `uci commit ruijie-auth` | 配置落盘 | 通过 |
| 账号 | 保存并应用（Save & Apply） | commit + `ruijie-auth reload` | 守护热重载，PID 不变 | 通过 |
| 账号 | 重置（Reset） | 前端表单重置 | 无后端调用 | 通过（UI） |
| 账号 | 密码弹窗 | `uci set …password` | 存储，`accounts` 不回显 | 通过 |
| 学校档案 | 查看（View） | `profile show --file` | 规范化 JSON 回显 | 通过 |
| 学校档案 | 导入（Import） | `profile import --file` + reload | 字段写入，备份文件生成 | 通过 |
| 学校档案 | 校验（Validate） | 前端 JSON.parse + 字段预览 | 合法/非法 JSON 均正确提示（源码静态核对） | 通过（UI） |
| 学校档案 | 应用档案（Apply profile） | `fs.write(profiles/X.json)` + `uci set`×N + `uci apply` + reload | 档案文件可写、13 字段写入、reload 成功 | 通过 |
| 学校档案 | 上传文件 | FileReader → textarea → 校验 | 与粘贴路径同逻辑 | 通过（UI） |
| 认证服务器 | 锁定/解锁 | `servers lock/unlock` + reload | locked true/false | 通过 |
| 认证服务器 | 重命名 | `servers rename` | 名称更新 | 通过 |
| 认证服务器 | 删除 | `servers remove` | 列表清空 | 通过 |
| 认证服务器 | 清除缓存 | `discovery clear` + reload | `{}`，文件删除 | 通过 |
| 认证服务器 | 刷新 | 页面 reload | 无后端副作用 | 通过（UI） |
| 设置 | 6 个分页 / 44 字段 | 见 §4.6 | 44 个 key 全部被 C 解析器识别 | 通过 |
| 设置 | 保存并应用 | `uci set/commit` + `ruijie-auth reload` + `ruijie-disguise restart` | 两项命令 exit 0，状态保持 | 通过 |
| 设置 | 保存/重置 | commit / 前端重置 | 落盘 / 无后端 | 通过 |
| MAC 地址 | 设置 MAC | `mac set` + ifup wan | UCI/设备/MAC 查询三者一致 | 通过 |
| MAC 地址 | 随机 MAC | `mac random` | 生成 `4e:…` 本地管理地址 | 通过 |
| MAC 地址 | 恢复硬件 | `mac clear` | 删除覆盖，回落真实硬件 MAC | 通过 |
| MAC 地址 | 刷新 | 页面 reload | 无后端副作用 | 通过（UI） |
| 调试 | 运行自检 | `selftest` | 6/6 通过 | 通过 |
| 调试 | 导出接口 | `interfaces --json` | 合法 JSON | 通过 |
| 调试 | 导出状态 | `status --json` | 合法 JSON | 通过 |
| 调试 | 清除探测缓存 | `discovery clear` | `{}` | 通过 |
| 调试 | 运行探测 | `probe [--device]` | `DNS 探测: 在线` | 通过 |
| 调试 | 生成私有尾 | `tail --username … --password … --mac …` | `len=565` hex 尾 | 通过 |
| 日志 | 3s 自动刷新 | `log --lines 400` | 400 行 | 通过 |

### 4.6 设置页字段完整性

LuCI 设置页 44 个 option key 与 `config.c` 的解析 key 全部匹配，
无“页面可写但守护不识别”的字段：

```text
ad_domain ad_timeout auth_mode autoguard check_interval
connectivity_domain connectivity_fallbacks connectivity_targets
connectivity_url device dhcp_mode dhcp_option82 dhcp_timeout
discovery_cache disguise enabled engine_version heartbeat
heartbeat_interval log_level logoff_first logoff_on_stop pause_on_home
portal_url preempt private_tail proactive_reauth quiet_end quiet_start
quiet_window reauth_interval repeats response_delay retries
retry_interval sam_host sam_port school_code self_service_url
service_name start_timeout static_id timeout update_url
```

---

## 5. netalive 功能矩阵

### 5.1 CLI

| ID | 功能 | 命令 | 实测原始证据 | 判定 |
|---|---|---|---|---|
| N01 | 版本 | `version` | `netalive 0.5.0-c3 commit=0.5.0-c3 2026-12-07` | 通过 |
| N02 | JSON 状态 | `status --json` | 含 time/state/rates/sources/window/stats/totals/accounting_ok；active 时含 streams | 通过 |
| N03 | 文本状态 | `status` | 中文表格：状态/消息/出口/速率/累计/统计/时间段 | 通过 |
| N04 | 接口列表 | `interfaces --json` | 12 项，含 `{"name":"wan","device":"wan","up":true}`、`wwan/phy0-sta0` | 通过 |
| N05 | 实时观察 | `monitor`（5s） | 表头 + 3 行采样，四路速率均输出 | 通过 |
| N06 | 下行探测 | `probe --direction down --url … --mbps 4 --seconds 2 --json` | `"ok":true,"achieved_bps":4335696,"bytes":1083924` | 通过 |
| N07 | 上行探测 | `probe --direction up --url http://115.169.22.22:8080/upload --mbps 2` | `"ok":true,"achieved_bps":2099024` | 通过 |
| N08 | 双向探测 | `probe --seconds 2 --json` | 逐源返回 ok/error（Apple 88.8 Mbps；aliyun `request: Error`；多源 `timeout: no data`） | 通过 |
| N09 | 节点池 dry | `nodes --dry --probe 2 --seconds 1 --concurrency 2 --json` | `电信 江苏南京 … achieved_bps 4724496` | 通过 |
| N10 | 节点池导入 | `nodes --direction down --json` | stdout JSON 合法；stderr `已写入 1 条…`；配置 downsource 6→7 | 通过 |
| N11 | 节点池上行 | `nodes --direction up --json` | stdout JSON 合法；`已写入 0 条`（URL 已存在，去重） | 通过 |
| N12 | 窗口用法 | `window`（无参） | 用法文本，exit 2 | 通过 |
| N13 | 非法方向 | `probe --direction sideways` | `--direction 只支持 down 或 up`，exit 2 | 通过（c3） |
| N14 | 未知命令 | `frobnicate` | `未知命令: frobnicate` + 用法，exit 2 | 通过 |

### 5.2 状态机 / 数据面（实测）

临时把窗口关闭、keep 降到 5/1 Mbps，观察完整循环后恢复：

```text
12:02:28 watch   监测中（空闲连续 2/3，其他流量 0.23 Mbps）
12:02:31 probing 探测测速源…
12:02:46 active  开始保持活跃
12:02:48 active  保持中（其他流量 0.01 Mbps / 下限 1.0）
                 down=苹果 CDN/4998003.87  up=南京节点/999584.81
nft self_tx 5403637 → 5409418 packets
nft self_rx 18972962 → 18993165 packets
```

| ID | 功能 | 期望 | 实测 | 判定 |
|---|---|---|---|---|
| N15 | 热重载 | commit 后数秒生效、PID 不变 | `pid_after=7123`（同前） | 通过 |
| N16 | 限速精度 | 下行≈keep_down、上行≈keep_up | 4,999,872 / 999,968 bps（5/1 Mbps） | 通过 |
| N17 | 生产限速 | 50/8 Mbps | active 时 49,988,821 / 7,993,542 bps | 通过 |
| N18 | nft 四路计数 | self 计数随流量增长 | self_tx +5781 包、self_rx +20203 包 | 通过 |
| N19 | 让行 | 其他流量 ≥ idle 时 ≤2s 停流 | 12:12:34 其他流量出现 → 12:12:36 `cooldown`，yields 3→4 | 通过 |
| N20 | 让行原因 | 记录 last_yield | `{"time":"…12:12:35","reason":"其他设备流量超过空闲下限"}` | 通过 |
| N21 | 冷却恢复 | 5s 冷却后回 watch/probe | 12:12:42 `watch`，随后 `probing` | 通过 |
| N22 | 探测期让行 | 探测中其他流量出现时再次让行 | `last_yield.reason="探测期间出现其他流量"` | 通过 |

### 5.3 配置增删改 / 生命周期

| ID | 操作 | 实测结果 | 还原 | 判定 |
|---|---|---|---|---|
| M01 | 新增下行源 | downsource 6→7，`sources_ok.down` 2→3 | 删除/还原 | 通过 |
| M02 | 修改下行源 | name/url 更新可见 | 还原 | 通过 |
| M03 | 拖拽排序 | `uci reorder` 到首位；匿名段重编号为 `@downsource[0]` | 还原 | 通过 |
| M04 | 删除下行源 | 用新段名删除成功，3→2 | md5 复原 | 通过 |
| M05 | 新增/删除上行源 | up 10→11→10 | md5 复原 | 通过 |
| M06 | 非法 window_start | UCI 保留 2000；守护内部 clamp 1440（`"start":1440`） | 还原 | 通过 |
| M07 | 非法 keep_down | UCI 保留 `abc`；守护回退默认 2 Mbps（`2000000`） | 还原 | 通过 |
| M08 | `window --start/--end` | UCI 420/1380，状态窗口同步 | 还原 | 通过 |
| M09 | `window --disable` | `window_enabled=0`，`in_window=true` | 还原 | 通过 |
| M10 | `window --from-auth` | 认证器 quiet_window=0 → 提示并设全天 | 还原 | 通过 |
| M11 | 非法分钟数 | `0..1440` 报错，exit 2 | 无写入 | 通过 |
| M12 | stop | 状态文件保留最后快照；nft 表删除 | start 后重建 | 通过 |
| M13 | start | 新 PID，nft 表重建、计数归零 | — | 通过 |
| M14 | restart | PID `13769 → 15058` | — | 通过 |
| M15 | disable/enable | `S96netalive` 链接移除/恢复 | — | 通过 |
| M16 | enabled=0 | 状态 `disabled | 未启用`；nft 表保留（守护未停） | 还原 | 通过 |
| M17 | enabled=1 | 回 watch/paused，按窗口判定 | 还原 | 通过 |
| M18 | SIGTERM 关停 | nft 表删除；`stats.json` 落盘 `saved_at` 本地时间 | 重启正常 | 通过 |

> `status` 在 daemon 停止后仍读到最后一份 status.json（与 Go 版一致，
> 文档写明“读状态文件”）；CLI 会显示更新时间，可据此判断陈旧。

### 5.4 LuCI 页面 — 逐按钮

| 页面 | 控件/按钮 | 实际动作 | 实测证据 | 判定 |
|---|---|---|---|---|
| 基本设置 | 状态面板（3s） | `netalive status --json` | 14 行字段均有值；active 时 streams 两行有名称/速率 | 通过 |
| 基本设置 | 启用保活 | `uci set enabled` + commit | disabled↔watch 切换 | 通过 |
| 基本设置 | 空闲下限/下行保持/上行保持 | `idle/keep_down/keep_up` | 状态 `idle_threshold_bps/keep_*_bps` 同步 | 通过 |
| 基本设置 | 启用下载/上传 | `enable_down/enable_up` | 配置解析器识别；active 流按方向启用 | 通过 |
| 基本设置 | 时间段开关/起止 | `window_enabled/start/end` | 窗口状态实时同步 | 通过 |
| 基本设置 | 出口接口多选 | `list egress` | 状态 `"egress":["wan"]`；nft set `@egress` 同步 | 通过 |
| 基本设置 | 保存并应用 | `uci commit`（mtime 热重载） | 2–3s 内生效，PID 不变 | 通过 |
| 基本设置 | 保存/重置 | commit / 前端重置 | 落盘 / 无后端 | 通过 |
| 下载源 | 新增 | `uci add downsource` | 计数 2→3 | 通过 |
| 下载源 | 删除 | `uci delete` | 3→2 | 通过 |
| 下载源 | 测试（每行 Test） | `probe --direction down --url … --json` | `ok:true, achieved_bps:…` | 通过 |
| 下载源 | 从节点池导入 | `nodes --direction down --json` | stdout 合法 JSON（提示在 stderr），配置 +1 | 通过 |
| 下载源 | 拖拽排序 | `uci reorder` | 顺序变化，匿名段重编号 | 通过 |
| 上传源 | 新增/删除 | `uci add/delete upsource` | 10→11→10 | 通过 |
| 上传源 | 测试 | `probe --direction up --url … --json` | `ok:true, achieved_bps:2099024` | 通过 |
| 上传源 | 从节点池导入 | `nodes --direction up --json` | stdout 合法 JSON；重复 URL 去重（写入 0 条） | 通过 |

---

## 6. 稳定性

| ID | 项 | 方法 | 结果 | 判定 |
|---|---|---|---|---|
| S01 | 并发状态读 | 50× `ruijie-auth status --json` | 50/50 合法，stderr 0 字节 | 通过 |
| S02 | 并发状态读 | 50× `netalive status --json` | 50/50 合法，stderr 0 字节 | 通过 |
| S03 | 服务重启 | stop/start/restart 多轮 | 始终单进程，认证/状态恢复 | 通过 |
| S04 | 控制面 | pause/resume/logoff/auth/reload 多轮 | 无崩溃，状态正确 | 通过 |
| S05 | 内核异常 | `dmesg` 过滤 segfault/page_fault/OOM | 计数 0 | 通过 |
| S06 | 资源（auth） | `/proc/<pid>/status` | VmRSS 848 kB，Threads 2，fds 12 | 通过 |
| S07 | 资源（netalive） | `/proc/<pid>/status` | VmRSS 1,672 kB，Threads 1，fds 3 | 通过 |
| S08 | 长稳（验证前） | 原 c2 进程连续运行 9.5h | 无重启/无内核故障；唯一异常是 §3.2 的 reload 抖动 | 通过（带缺陷） |
| S09 | 修复后抖动 | 61s 采样 | wwan ifup +2，认证 +0 | 通过 |
| S10 | 内存 | `free -m` | total 249 MB，available 89 MB | 通过 |

---

## 7. 产物

| 产物 | 大小 | SHA256 |
|---|---|---|
| `ruijie-auth_0.15.0-c3_mipsel_24kc.ipk` | 548,541 | `c1bd5ab1d1863bc0f21c91dd0574af7a5eb81f1ae7b8a93a2348381081907cb8` |
| `netalive_0.5.0-c3_mipsel_24kc.ipk` | 62,740 | `8fcd360e348a692474c06908cd802b10bf34171937249bf1e65fd94f6fd1825d` |

- 两包已安装到 R3G；工具包顶层已收录
  `MiR3G_V1_Openwrt_{ruijie-auth_0.15.0-c3,netalive_0.5.0-c3}.ipk`，
  `checksums.txt` 54 项全部 OK。
- 源码提交：`fix(netalive): …`、`fix(ruijie-auth): …`（见 Git 历史）。
- 0.15.5 镜像本身仍内置 c2；构建脚本默认版本已改为 c3，下次镜像
  构建才把 c3 烘进 rootfs。

## 8. 复现与回滚

```sh
# 安装修复版
opkg install ruijie-auth_0.15.0-c3_mipsel_24kc.ipk
opkg install netalive_0.5.0-c3_mipsel_24kc.ipk
/etc/init.d/ruijie-auth restart
/etc/init.d/netalive restart

# 回滚（工具包 Backup/ 或顶层 c2 ipk）
opkg install --force-reinstall MiR3G_V1_Openwrt_ruijie-auth_0.15.0-c2.ipk
opkg install --force-reinstall MiR3G_V1_Openwrt_netalive_0.5.0-c2.ipk
```

## 9. 遗留说明

1. c3 生效后 netalive 会按现有配置在 06:00–24:00 真实保持
   50/8 Mbps；此前因 UTC 缺陷实际只在本地 14:00–24:00 运行。
   流量消耗属配置行为；需要更低消耗时改 `keep_down/keep_up`。
2. `wwan`（phy0-sta0）仍会被 wwan-watchdog 高频重连，这是设备侧
   部署脚本，不在通用固件内；c3 已使认证不受其影响。
3. `netalive status` 在守护停止后仍显示最后快照（与 Go 版一致）；
   需要严格探活时以 init 状态/进程为准。
4. LuCI 的 HTTP 登录需要设备 root 口令，本次逐按钮验证采用按钮所
   调用的同一 `fs.exec`/`uci` 底层命令完成；ACL 文件与实际路径、
   可执行位已静态核对一致。
